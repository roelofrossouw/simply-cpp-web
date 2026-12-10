// XML as compact JSON text (xml_json.h). libxml2 parses the document into a tree, which is walked once,
// writing JSON straight into one string: no JSON library, no tree of its own, so the bytes depend
// on nothing but the document and the options.

#include <sc/web/xml_json.h>

#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>

namespace sc::web {
    namespace {
        constexpr std::string_view xsi_namespace = "http://www.w3.org/2001/XMLSchema-instance";
        constexpr std::string_view soap11_namespace = "http://schemas.xmlsoap.org/soap/envelope/";
        constexpr std::string_view soap12_namespace = "http://www.w3.org/2003/05/soap-envelope";

        std::string_view view(const xmlChar *text) {
            return text ? std::string_view{reinterpret_cast<const char *>(text)} : std::string_view{};
        }

        // A name without its prefix. A prefix that was never declared stays in libxml2's name
        // ("typ:Input", no namespace): it goes too.
        std::string_view local_name(const xmlChar *name, const xmlNs *ns) {
            std::string_view local = view(name);
            if (!ns) {
                if (const auto colon = local.rfind(':'); colon != std::string_view::npos) local.remove_prefix(colon + 1);
            }
            return local;
        }

        bool is_blank(const std::string_view text) {
            return std::all_of(text.begin(), text.end(), [](const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
        }

        // -?(0|[1-9][0-9]*)(\.[0-9]+)?, and not a negative zero (-0, -0.00), which a database
        // number would print as 0: what's written is what every reader prints back.
        bool is_plain_number(const std::string_view text) {
            std::size_t i = 0;
            const std::size_t size = text.size();
            const bool negative = i < size && text[i] == '-';
            if (negative) ++i;
            if (i == size) return false;
            if (text[i] == '0') {
                ++i;
            } else if (text[i] >= '1' && text[i] <= '9') {
                while (i < size && text[i] >= '0' && text[i] <= '9') ++i;
            } else {
                return false;
            }
            if (i < size && text[i] == '.') {
                const std::size_t digits = ++i;
                while (i < size && text[i] >= '0' && text[i] <= '9') ++i;
                if (i == digits) return false;
            }
            if (i != size) return false;
            if (negative) return text.find_first_of("123456789") != std::string_view::npos;
            return true;
        }

        bool is_xsi(const xmlAttr *at) { return at->ns && view(at->ns->href) == xsi_namespace; }

        // An attribute's value: in place when it's one text node (the usual case), else joined.
        std::string_view attribute_value(const xmlAttr *at, std::string &joined) {
            const xmlNode *value = at->children;
            if (!value) return {};
            if (!value->next && value->type == XML_TEXT_NODE) return view(value->content);
            xmlChar *all = xmlNodeListGetString(at->doc, value, 1);
            joined.assign(view(all));
            xmlFree(all);
            return joined;
        }

        // Whether a pattern (* any run, ? one character) matches the whole text.
        bool glob(const std::string_view pattern, const std::string_view text) {
            std::size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
            while (t < text.size()) {
                if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
                    ++p;
                    ++t;
                } else if (p < pattern.size() && pattern[p] == '*') {
                    star = p++;
                    mark = t;
                } else if (star != std::string_view::npos) {
                    p = star + 1;
                    t = ++mark;
                } else {
                    return false;
                }
            }
            while (p < pattern.size() && pattern[p] == '*') ++p;
            return p == pattern.size();
        }

        bool any_glob(const std::vector<std::string> &patterns, const std::string_view text) {
            return std::any_of(patterns.begin(), patterns.end(), [&](const std::string &pattern) { return glob(pattern, text); });
        }

        bool listed(const std::vector<std::string> &values, const std::string_view text) {
            return std::find(values.begin(), values.end(), text) != values.end();
        }

        bool is_space(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

        std::string_view trimmed(std::string_view text) {
            while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
            while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
            return text;
        }

        constexpr int nested_depth = 4; // nested_xml: documents inside documents, at most

        void convert(std::string_view xml, const xml_json_options &options, const xml_json_filter &filter, int depth, std::string &out);

        class writer {
        public:
            writer(const xml_json_options &options, const xml_json_filter &filter, std::string &out, const bool interned, const int depth)
                : options_(options), filter_(filter), out_(out), interned_(interned), depth_(depth) {
            }

            // The value of the document's starting element (the SOAP Body, options.root's element).
            void top_value(const xmlNode *node) {
                std::string buffer;
                const std::size_t start = out_.size();
                if (!element_value(node, element_key(node, buffer), false) || (filter_.strip_empty && empty_value(start))) {
                    out_.resize(start);
                    out_ += "null";
                }
            }

            // {"Root": value}
            void top_member(const xmlNode *root) {
                std::string buffer;
                const std::string_view name = element_key(root, buffer);
                if (!filter_.drop_keys.empty() && any_glob(filter_.drop_keys, name)) {
                    out_ += filter_.strip_empty ? "null" : "{}";
                    return;
                }
                const std::size_t start = out_.size();
                out_ += "{\"";
                escaped(name);
                out_ += "\":";
                const std::size_t value = out_.size();
                if (!element_value(root, name, false) || (filter_.strip_empty && empty_value(value))) {
                    out_.resize(start);
                    out_ += filter_.strip_empty ? "null" : "{}";
                    return;
                }
                out_ += '}';
            }

        private:
            // Writes an element's value; false (nothing written) when drop_values leaves it out.
            // key: the element's key, which type_keys and string_keys go by.
            bool element_value(const xmlNode *node, const std::string_view key, const bool in_array) {
                // xsi:nil="true" is null, whatever else it has
                bool attributes = false;
                for (const xmlAttr *at = node->properties; at; at = at->next) {
                    if (is_xsi(at) && view(at->name) == "nil") {
                        std::string joined;
                        if (const auto value = attribute_value(at, joined); value == "true" || value == "1") {
                            out_ += "null";
                            return true;
                        }
                        continue;
                    }
                    if (!attributes && attribute_kept(at)) attributes = true;
                }

                // Its text: in place when it's one piece, else joined
                bool elements = false;
                std::string_view text;
                std::string joined;
                bool pieces = false;
                for (const xmlNode *child = node->children; child; child = child->next) {
                    switch (child->type) {
                        case XML_ELEMENT_NODE:
                            if (!elements && element_kept(child)) elements = true;
                            break;
                        case XML_TEXT_NODE:
                        case XML_CDATA_SECTION_NODE:
                            add_text(text, joined, pieces, view(child->content));
                            break;
                        case XML_ENTITY_REF_NODE: {
                            xmlChar *content = xmlNodeGetContent(child);
                            add_text(text, joined, pieces, view(content));
                            xmlFree(content);
                            break;
                        }
                        default:
                            break;
                    }
                }
                if (pieces) text = joined;
                const bool has_text = !is_blank(text);

                if (!attributes && !elements) {
                    if (has_text) return scalar(text, key, !in_array, true);
                    out_ += "null";
                    return true;
                }

                out_ += '{';
                bool first = true;
                std::string key_buffer, value_buffer;
                for (const xmlAttr *at = node->properties; at; at = at->next) {
                    if (is_xsi(at) && view(at->name) == "nil") continue;
                    if (!attribute_kept(at)) continue;
                    comma(first);
                    const std::string_view attribute = attribute_key(at, key_buffer);
                    out_ += '"';
                    escaped(attribute);
                    out_ += "\":";
                    scalar(attribute_value(at, value_buffer), attribute, false, false);
                }
                if (elements) children(node, first);
                if (has_text && (filter_.drop_keys.empty() || !any_glob(filter_.drop_keys, "#text"))) {
                    const std::size_t start = out_.size();
                    const bool was_first = first;
                    comma(first);
                    out_ += "\"#text\":";
                    const std::size_t value = out_.size();
                    if (!scalar(text, key, true, true) || (filter_.strip_empty && empty_value(value))) {
                        out_.resize(start);
                        first = was_first;
                    }
                }
                out_ += '}';
                return true;
            }

            // An element's key: its local name, or prefix:name with options.prefixes. buffer holds
            // it when it has to be put together.
            std::string_view element_key(const xmlNode *node, std::string &buffer) const {
                if (!options_.prefixes) return local_name(node->name, node->ns);
                if (!node->ns || !node->ns->prefix) return view(node->name);
                buffer.assign(view(node->ns->prefix));
                buffer += ':';
                buffer.append(view(node->name));
                return buffer;
            }

            // "@name" (or "@prefix:name").
            std::string_view attribute_key(const xmlAttr *at, std::string &buffer) const {
                buffer.assign("@");
                if (options_.prefixes && at->ns && at->ns->prefix) {
                    buffer.append(view(at->ns->prefix));
                    buffer += ':';
                    buffer.append(view(at->name));
                } else {
                    buffer.append(options_.prefixes ? view(at->name) : local_name(at->name, at->ns));
                }
                return buffer;
            }

            // Whether drop_keys, drop_values and strip_empty leave an attribute in.
            bool attribute_kept(const xmlAttr *at) const {
                if (filter_.drop_keys.empty() && filter_.drop_values.empty() && !filter_.strip_empty) return true;
                std::string buffer;
                if (!filter_.drop_keys.empty() && any_glob(filter_.drop_keys, attribute_key(at, buffer))) return false;
                if (filter_.drop_values.empty() && !filter_.strip_empty) return true;
                std::string joined;
                std::string_view value = attribute_value(at, joined);
                if (filter_.trim) value = trimmed(value);
                if (listed(filter_.drop_values, value)) return false;
                if (filter_.strip_empty && (value.empty() || listed(filter_.null_values, value))) return false;
                return true;
            }

            // Whether drop_keys leaves an element in.
            bool element_kept(const xmlNode *node) const {
                if (filter_.drop_keys.empty()) return true;
                std::string buffer;
                return !any_glob(filter_.drop_keys, element_key(node, buffer));
            }

            static bool empty_value(const std::string_view json) { return json == "null" || json == "\"\"" || json == "{}" || json == "[]"; }
            bool empty_value(const std::size_t start) const { return empty_value(std::string_view{out_}.substr(start)); }
            bool empty_container(const std::size_t start) const {
                const std::string_view json = std::string_view{out_}.substr(start);
                return json == "{}" || json == "[]";
            }

            static void add_text(std::string_view &text, std::string &joined, bool &pieces, const std::string_view piece) {
                if (piece.empty()) return;
                if (!pieces && text.empty()) {
                    text = piece;
                    return;
                }
                if (!pieces) {
                    joined.assign(text);
                    pieces = true;
                }
                joined.append(piece);
            }

            // Whether two elements have the same key: the same local name, and with prefixes kept
            // the same prefix too.
            bool same_key(const xmlNode *a, const xmlNode *b) const {
                if (options_.prefixes) {
                    const auto prefix = [](const xmlNode *n) { return n->ns ? view(n->ns->prefix) : std::string_view{}; };
                    return a->name == b->name ? prefix(a) == prefix(b) : view(a->name) == view(b->name) && prefix(a) == prefix(b);
                }
                if (a->name == b->name) return true; // names come from one dictionary: usually the same pointer
                // In a namespace the name has no prefix. Parsed with a dictionary (as here), equal names
                // are one pointer, so different pointers are different names.
                if (a->ns && b->ns) {
                    if (interned_) return false;
                    return std::strcmp(reinterpret_cast<const char *>(a->name), reinterpret_cast<const char *>(b->name)) == 0;
                }
                return local_name(a->name, a->ns) == local_name(b->name, b->ns);
            }

            bool always_array(const xmlNode *node) const {
                if (options_.arrays.empty()) return false;
                const std::string_view name = local_name(node->name, node->ns);
                return std::find(options_.arrays.begin(), options_.arrays.end(), name) != options_.arrays.end();
            }

            // The child elements, grouped by key in the order each key first appears.
            void children(const xmlNode *node, bool &first) {
                std::string buffer;
                for (const xmlNode *child = node->children; child; child = child->next) {
                    if (child->type != XML_ELEMENT_NODE) continue;
                    bool seen = false;
                    for (const xmlNode *before = node->children; before != child; before = before->next) {
                        if (before->type == XML_ELEMENT_NODE && same_key(before, child)) {
                            seen = true;
                            break;
                        }
                    }
                    if (seen) continue;
                    const std::string_view name = element_key(child, buffer);
                    if (!filter_.drop_keys.empty() && any_glob(filter_.drop_keys, name)) continue;
                    bool repeated = false;
                    for (const xmlNode *after = child->next; after; after = after->next) {
                        if (after->type == XML_ELEMENT_NODE && same_key(after, child)) {
                            repeated = true;
                            break;
                        }
                    }
                    const std::size_t start = out_.size();
                    const bool was_first = first;
                    comma(first);
                    out_ += '"';
                    escaped(name);
                    out_ += "\":";
                    const std::size_t value = out_.size();
                    bool kept = true;
                    if (repeated || always_array(child)) {
                        out_ += '[';
                        bool first_item = true;
                        for (const xmlNode *item = child; item; item = item->next) {
                            if (item->type != XML_ELEMENT_NODE || !same_key(item, child)) continue;
                            const std::size_t item_start = out_.size();
                            const bool was_first_item = first_item;
                            comma(first_item);
                            const std::size_t item_value = out_.size();
                            element_value(item, name, true);
                            if (filter_.strip_empty && empty_container(item_value)) {
                                out_.resize(item_start);
                                first_item = was_first_item;
                            }
                        }
                        out_ += ']';
                    } else {
                        kept = element_value(child, name, false);
                    }
                    if (!kept || (filter_.strip_empty && empty_value(value))) {
                        out_.resize(start);
                        first = was_first;
                    }
                }
            }

            void comma(bool &first) {
                if (!first) out_ += ',';
                first = false;
            }

            bool typed(const std::string_view key) const {
                bool typed = filter_.type_keys.empty() ? options_.types : any_glob(filter_.type_keys, key);
                if (typed && !filter_.string_keys.empty() && any_glob(filter_.string_keys, key)) typed = false;
                return typed;
            }

            // Text as a JSON value; false (nothing written) when drop_values leaves it out, which
            // only may_drop allows. may_nest: nested_xml may read it as a document.
            bool scalar(std::string_view text, const std::string_view key, const bool may_drop, const bool may_nest) {
                if (filter_.trim) text = trimmed(text);
                if (may_drop && !filter_.drop_values.empty() && listed(filter_.drop_values, text)) return false;
                if (!filter_.null_values.empty() && listed(filter_.null_values, text)) {
                    out_ += "null";
                    return true;
                }
                if (may_nest && filter_.nested_xml && depth_ < nested_depth) {
                    if (const std::string_view document = trimmed(text); document.starts_with('<') && nested(document)) return true;
                }
                if ((text == "true" || text == "false" || is_plain_number(text)) && typed(key)) {
                    out_ += text;
                    return true;
                }
                out_ += '"';
                escaped(text);
                out_ += '"';
                return true;
            }

            // A document in the text, converted in its place; false when it isn't one.
            bool nested(const std::string_view document) {
                xml_json_options options = options_;
                options.root.clear();
                options.encoding = "UTF-8"; // libxml2 gave the text as UTF-8, whatever its declaration says
                std::string json;
                try {
                    convert(document, options, filter_, depth_ + 1, json);
                } catch (const error &) {
                    return false;
                }
                out_ += json;
                return true;
            }

            // A string's content, escaped as JSON needs and nothing more.
            void escaped(const std::string_view text) {
                static constexpr char hex[] = "0123456789abcdef";
                std::size_t start = 0;
                for (std::size_t i = 0; i < text.size(); ++i) {
                    const auto c = static_cast<unsigned char>(text[i]);
                    if (c >= 0x20 && c != '"' && c != '\\') continue;
                    out_.append(text.substr(start, i - start));
                    start = i + 1;
                    switch (c) {
                        case '"': out_ += "\\\""; break;
                        case '\\': out_ += "\\\\"; break;
                        case '\n': out_ += "\\n"; break;
                        case '\r': out_ += "\\r"; break;
                        case '\t': out_ += "\\t"; break;
                        case '\b': out_ += "\\b"; break;
                        case '\f': out_ += "\\f"; break;
                        default:
                            out_ += "\\u00";
                            out_ += hex[c >> 4];
                            out_ += hex[c & 0xf];
                    }
                }
                out_.append(text.substr(start));
            }

            const xml_json_options &options_;
            const xml_json_filter &filter_;
            std::string &out_;
            bool interned_; // the document's names are in a dictionary
            int depth_;     // nested_xml: how many documents this one is inside
        };

        // The first element, in document order, with this local name.
        const xmlNode *find_element(const xmlNode *node, const std::string_view name) {
            while (node) {
                if (node->type == XML_ELEMENT_NODE && local_name(node->name, node->ns) == name) return node;
                if (node->children && node->type == XML_ELEMENT_NODE) {
                    node = node->children;
                    continue;
                }
                while (node && !node->next) {
                    node = node->parent;
                    if (node && node->type != XML_ELEMENT_NODE) return nullptr; // back at the document
                }
                if (node) node = node->next;
            }
            return nullptr;
        }

        // A SOAP Envelope's Body, if root is one.
        const xmlNode *soap_body(const xmlNode *root) {
            if (!root->ns || view(root->name) != "Envelope") return nullptr;
            const std::string_view href = view(root->ns->href);
            if (href != soap11_namespace && href != soap12_namespace) return nullptr;
            for (const xmlNode *child = root->children; child; child = child->next) {
                if (child->type == XML_ELEMENT_NODE && view(child->name) == "Body" && child->ns && view(child->ns->href) == href) return child;
            }
            return nullptr;
        }

        void initialise() {
            static std::once_flag once;
            std::call_once(once, [] { xmlInitParser(); });
        }

        struct document_deleter {
            void operator()(xmlDoc *document) const { xmlFreeDoc(document); }
        };

        struct context_deleter {
            void operator()(xmlParserCtxt *context) const { xmlFreeParserCtxt(context); }
        };
    }

    namespace {
        void convert(std::string_view xml, const xml_json_options &options, const xml_json_filter &filter, const int depth, std::string &out) {
            initialise();
            // A UTF-8 byte order mark: libxml2 skips it only when it finds the encoding itself
            if (!options.encoding.empty() && xml.starts_with("\xEF\xBB\xBF")) {
                std::string name = options.encoding;
                std::erase(name, '-');
                std::transform(name.begin(), name.end(), name.begin(), [](const unsigned char c) { return static_cast<char>(std::toupper(c)); });
                if (name == "UTF8") xml.remove_prefix(3);
            }
            const std::unique_ptr<xmlParserCtxt, context_deleter> context{xmlNewParserCtxt()};
            if (!context) throw error{"sc::web: out of memory"};
            // As document::parse(): no network, no external DTD or entity; errors kept, not printed.
            // COMPACT keeps short text inside its node: fewer allocations, the same tree.
            constexpr int parse_options = XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_COMPACT;
            if (xml.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) throw error{"sc::web: the XML is too large"};
            const std::unique_ptr<xmlDoc, document_deleter> document{
                xmlCtxtReadMemory(context.get(), xml.data(), static_cast<int>(xml.size()), nullptr,
                                  options.encoding.empty() ? nullptr : options.encoding.c_str(), parse_options)};
            const xmlNode *root = document ? xmlDocGetRootElement(document.get()) : nullptr;
            if (!root) {
                std::string message = "not XML";
                if (const xmlError *problem = xmlCtxtGetLastError(context.get()); problem && problem->message) {
                    message = std::string{problem->message};
                    while (!message.empty() && (message.back() == '\n' || message.back() == ' ')) message.pop_back();
                    message += " (line " + std::to_string(problem->line) + ")";
                }
                throw error{"sc::web: " + message};
            }

            out.reserve(xml.size());
            writer write{options, filter, out, document->dict != nullptr, depth};
            if (!options.root.empty()) {
                if (const xmlNode *start = find_element(root, options.root)) write.top_value(start);
                else out = "null";
            } else if (const xmlNode *body = options.soap ? soap_body(root) : nullptr) {
                write.top_value(body);
            } else {
                write.top_member(root);
            }
        }
    }

    std::string xml_to_json(const std::string_view xml, const xml_json_options &options, const xml_json_filter &filter) {
        std::string out;
        convert(xml, options, filter, 0, out);
        return out;
    }

    std::string xml_to_json(const std::string_view xml, const xml_json_options &options) {
        static const xml_json_filter none;
        return xml_to_json(xml, options, none);
    }
}
