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

        class writer {
        public:
            writer(const xml_json_options &options, std::string &out, const bool interned) : options_(options), out_(out), interned_(interned) {
            }

            void element_value(const xmlNode *node) {
                // xsi:nil="true" is null, whatever else it has
                bool attributes = false;
                for (const xmlAttr *at = node->properties; at; at = at->next) {
                    if (is_xsi(at) && view(at->name) == "nil") {
                        std::string joined;
                        if (const auto value = attribute_value(at, joined); value == "true" || value == "1") {
                            out_ += "null";
                            return;
                        }
                        continue;
                    }
                    attributes = true;
                }

                // Its text: in place when it's one piece, else joined
                bool elements = false;
                std::string_view text;
                std::string joined;
                bool pieces = false;
                for (const xmlNode *child = node->children; child; child = child->next) {
                    switch (child->type) {
                        case XML_ELEMENT_NODE:
                            elements = true;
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
                    if (has_text) scalar(text);
                    else out_ += "null";
                    return;
                }

                out_ += '{';
                bool first = true;
                std::string value_buffer;
                for (const xmlAttr *at = node->properties; at; at = at->next) {
                    if (is_xsi(at) && view(at->name) == "nil") continue;
                    comma(first);
                    out_ += "\"@";
                    if (options_.prefixes && at->ns && at->ns->prefix) {
                        escaped(view(at->ns->prefix));
                        out_ += ':';
                        escaped(view(at->name));
                    } else {
                        escaped(options_.prefixes ? view(at->name) : local_name(at->name, at->ns));
                    }
                    out_ += "\":";
                    scalar(attribute_value(at, value_buffer));
                }
                if (elements) children(node, first);
                if (has_text) {
                    comma(first);
                    out_ += "\"#text\":";
                    scalar(text);
                }
                out_ += '}';
            }

            void key(const xmlNode *node) {
                out_ += '"';
                if (options_.prefixes) {
                    if (node->ns && node->ns->prefix) {
                        escaped(view(node->ns->prefix));
                        out_ += ':';
                    }
                    escaped(view(node->name));
                } else {
                    escaped(local_name(node->name, node->ns));
                }
                out_ += "\":";
            }

        private:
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
                    bool repeated = false;
                    for (const xmlNode *after = child->next; after; after = after->next) {
                        if (after->type == XML_ELEMENT_NODE && same_key(after, child)) {
                            repeated = true;
                            break;
                        }
                    }
                    comma(first);
                    key(child);
                    if (repeated || always_array(child)) {
                        out_ += '[';
                        bool first_item = true;
                        for (const xmlNode *item = child; item; item = item->next) {
                            if (item->type != XML_ELEMENT_NODE || !same_key(item, child)) continue;
                            comma(first_item);
                            element_value(item);
                        }
                        out_ += ']';
                    } else {
                        element_value(child);
                    }
                }
            }

            void comma(bool &first) {
                if (!first) out_ += ',';
                first = false;
            }

            void scalar(const std::string_view text) {
                if (options_.types && (text == "true" || text == "false" || is_plain_number(text))) {
                    out_ += text;
                    return;
                }
                out_ += '"';
                escaped(text);
                out_ += '"';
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
            std::string &out_;
            bool interned_; // the document's names are in a dictionary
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

    std::string xml_to_json(std::string_view xml, const xml_json_options &options) {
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

        std::string out;
        out.reserve(xml.size());
        writer write{options, out, document->dict != nullptr};
        if (!options.root.empty()) {
            if (const xmlNode *start = find_element(root, options.root)) write.element_value(start);
            else out = "null";
        } else if (const xmlNode *body = options.soap ? soap_body(root) : nullptr) {
            write.element_value(body);
        } else {
            out += '{';
            write.key(root);
            write.element_value(root);
            out += '}';
        }
        return out;
    }
}
