// XML as compact JSON text (xml_json.h). libxml2 parses the document into a tree, which is walked once,
// writing JSON straight into one string: no JSON library, no tree of its own, so the bytes depend
// on nothing but the document and the settings. What the filter and the shape leave out is written
// and then cut off again (a member is only known to be empty once it's written): no second pass.

#include <sc/web/xml_json.h>

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlreader.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace sc::web {
    namespace {
        constexpr std::string_view xsi_namespace = "http://www.w3.org/2001/XMLSchema-instance";
        constexpr std::string_view soap11_namespace = "http://schemas.xmlsoap.org/soap/envelope/";
        constexpr std::string_view soap12_namespace = "http://www.w3.org/2003/05/soap-envelope";
        constexpr int nested_depth = 4; // nested_xml: documents inside documents, at most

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

        bool is_space(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

        bool is_blank(const std::string_view text) { return std::all_of(text.begin(), text.end(), is_space); }

        std::string_view trimmed(std::string_view text) {
            while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
            while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
            return text;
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

        bool digits(const std::string_view text, const std::size_t from, const std::size_t count) {
            if (text.size() < from + count) return false;
            for (std::size_t i = from; i < from + count; ++i) {
                if (text[i] < '0' || text[i] > '9') return false;
            }
            return true;
        }

        // YYYY-MM-DDT00:00:00, then .0..., then Z or +hh:mm / -hh:mm, each optional: its date, else empty.
        std::string_view midnight_date(const std::string_view text) {
            if (text.size() < 19 || !digits(text, 0, 4) || text[4] != '-' || !digits(text, 5, 2) || text[7] != '-' || !digits(text, 8, 2) ||
                text.substr(10, 9) != "T00:00:00")
                return {};
            std::size_t i = 19;
            if (i < text.size() && text[i] == '.') {
                ++i;
                const std::size_t zeros = i;
                while (i < text.size() && text[i] == '0') ++i;
                if (i == zeros) return {};
            }
            if (i < text.size() && text[i] == 'Z') {
                ++i;
            } else if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
                if (!digits(text, i + 1, 2) || text.size() < i + 6 || text[i + 3] != ':' || !digits(text, i + 4, 2)) return {};
                i += 6;
            }
            return i == text.size() ? text.substr(0, 10) : std::string_view{};
        }

        char lower(const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

        // Whether a pattern (* any run, ? one character) matches the whole text; nocase: ASCII case aside.
        bool glob(const std::string_view pattern, const std::string_view text, const bool nocase) {
            std::size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
            while (t < text.size()) {
                if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t] || (nocase && lower(pattern[p]) == lower(text[t])))) {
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

        bool listed(const std::vector<std::string> &values, const std::string_view text) {
            return std::find(values.begin(), values.end(), text) != values.end();
        }

        bool is_xsi(const xmlAttr *at) { return at->ns && view(at->ns->href) == xsi_namespace; }
        bool is_nil(const xmlAttr *at) { return is_xsi(at) && view(at->name) == "nil"; }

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

        // Whether an element's local name and its parents' match a path ("a/b", "/a/b"; * and ?).
        bool element_path(const xmlNode *node, std::string_view path, const bool nocase) {
            const bool anchored = path.starts_with('/');
            if (anchored) path.remove_prefix(1);
            while (true) {
                if (!node || node->type != XML_ELEMENT_NODE) return false;
                const auto slash = path.rfind('/');
                const std::string_view part = slash == std::string_view::npos ? path : path.substr(slash + 1);
                if (!glob(part, local_name(node->name, node->ns), nocase)) return false;
                node = node->parent;
                if (slash == std::string_view::npos) break;
                path = path.substr(0, slash);
            }
            return !anchored || !node || node->type != XML_ELEMENT_NODE;
        }

        // The elements a path names, in document order; with all off the first only, and never inside one found.
        void find_elements(const xmlNode *node, const std::string_view path, const bool nocase, const bool all, std::vector<const xmlNode *> &found) {
            while (node) {
                bool descend = node->type == XML_ELEMENT_NODE && node->children;
                if (node->type == XML_ELEMENT_NODE && element_path(node, path, nocase)) {
                    found.push_back(node);
                    if (!all) return;
                    descend = false;
                }
                if (descend) {
                    node = node->children;
                    continue;
                }
                while (node && !node->next) {
                    node = node->parent;
                    if (node && node->type != XML_ELEMENT_NODE) return; // back at the document
                }
                if (node) node = node->next;
            }
        }

        // A string's content, escaped as JSON needs and nothing more.
        void append_escaped(std::string &out, const std::string_view text) {
            static constexpr char hex[] = "0123456789abcdef";
            std::size_t start = 0;
            for (std::size_t i = 0; i < text.size(); ++i) {
                const auto c = static_cast<unsigned char>(text[i]);
                if (c >= 0x20 && c != '"' && c != '\\') continue;
                out.append(text.substr(start, i - start));
                start = i + 1;
                switch (c) {
                    case '"': out += "\\\""; break;
                    case '\\': out += "\\\\"; break;
                    case '\n': out += "\\n"; break;
                    case '\r': out += "\\r"; break;
                    case '\t': out += "\\t"; break;
                    case '\b': out += "\\b"; break;
                    case '\f': out += "\\f"; break;
                    default:
                        out += "\\u00";
                        out += hex[c >> 4];
                        out += hex[c & 0xf];
                }
            }
            out.append(text.substr(start));
        }

        // A JSON string's content (as written here) decoded: only the escapes append_escaped writes,
        // and \u00XX.
        std::string unescaped(const std::string_view text) {
            std::string out;
            out.reserve(text.size());
            for (std::size_t i = 0; i < text.size(); ++i) {
                if (text[i] != '\\' || i + 1 == text.size()) {
                    out += text[i];
                    continue;
                }
                switch (const char c = text[++i]) {
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'u':
                        if (i + 4 < text.size()) {
                            out += static_cast<char>(std::stoi(std::string{text.substr(i + 3, 2)}, nullptr, 16));
                            i += 4;
                        }
                        break;
                    default: out += c;
                }
            }
            return out;
        }

        // The end of the compact JSON value (as written here) that starts at i.
        std::size_t value_end(const std::string_view json, std::size_t i) {
            if (json[i] == '"') {
                for (++i; json[i] != '"'; ++i) {
                    if (json[i] == '\\') ++i;
                }
                return i + 1;
            }
            if (json[i] == '{' || json[i] == '[') {
                int depth = 0;
                for (; i < json.size(); ++i) {
                    const char c = json[i];
                    if (c == '"') {
                        i = value_end(json, i) - 1;
                    } else if (c == '{' || c == '[') {
                        ++depth;
                    } else if ((c == '}' || c == ']') && --depth == 0) {
                        return i + 1;
                    }
                }
                return i;
            }
            while (i < json.size() && json[i] != ',' && json[i] != '}' && json[i] != ']') ++i;
            return i;
        }

        // Compact JSON (as written here) with every object's keys in jsonb's order: shorter first,
        // then by bytes; of keys written twice the last.
        void sorted_json(const std::string_view json, std::string &out) {
            if (json.empty() || (json[0] != '{' && json[0] != '[')) {
                out += json;
                return;
            }
            if (json[0] == '[') {
                out += '[';
                std::size_t i = 1;
                bool first = true;
                while (json[i] != ']') {
                    if (!first) out += ',';
                    first = false;
                    const std::size_t end = value_end(json, i);
                    sorted_json(json.substr(i, end - i), out);
                    i = end;
                    if (json[i] == ',') ++i;
                }
                out += ']';
                return;
            }
            struct member {
                std::string key;
                std::string_view written; // "key":
                std::string_view value;
            };
            std::vector<member> members;
            std::size_t i = 1;
            while (json[i] != '}') {
                const std::size_t key_end = value_end(json, i);
                const std::size_t end = value_end(json, key_end + 1);
                members.push_back({unescaped(json.substr(i + 1, key_end - i - 2)), json.substr(i, key_end + 1 - i), json.substr(key_end + 1, end - key_end - 1)});
                i = end;
                if (json[i] == ',') ++i;
            }
            std::stable_sort(members.begin(), members.end(), [](const member &a, const member &b) {
                return a.key.size() != b.key.size() ? a.key.size() < b.key.size() : a.key < b.key;
            });
            out += '{';
            bool first = true;
            for (std::size_t m = 0; m < members.size(); ++m) {
                if (m + 1 < members.size() && members[m + 1].key == members[m].key) continue; // the last wins
                if (!first) out += ',';
                first = false;
                out += members[m].written;
                sorted_json(members[m].value, out);
            }
            out += '}';
        }

        std::string sorted_json(const std::string_view json) {
            std::string out;
            out.reserve(json.size());
            sorted_json(json, out);
            return out;
        }

        // Compact JSON (as written here: no white space) as PHP's JSON_PRETTY_PRINT has it.
        std::string pretty_json(const std::string_view json) {
            std::string out;
            out.reserve(json.size() * 2);
            int depth = 0;
            bool in_string = false;
            const auto line = [&] {
                out += '\n';
                out.append(static_cast<std::size_t>(depth) * 4, ' ');
            };
            for (std::size_t i = 0; i < json.size(); ++i) {
                const char c = json[i];
                if (in_string) {
                    out += c;
                    if (c == '\\') out += json[++i];
                    else if (c == '"') in_string = false;
                    continue;
                }
                switch (c) {
                    case '"':
                        in_string = true;
                        out += c;
                        break;
                    case '{':
                    case '[':
                        out += c;
                        if (i + 1 < json.size() && (json[i + 1] == '}' || json[i + 1] == ']')) {
                            out += json[++i];
                        } else {
                            ++depth;
                            line();
                        }
                        break;
                    case '}':
                    case ']':
                        --depth;
                        line();
                        out += c;
                        break;
                    case ',':
                        out += c;
                        line();
                        break;
                    case ':':
                        out += ": ";
                        break;
                    default:
                        out += c;
                }
            }
            return out;
        }

        bool is_digit(const char c) { return c >= '0' && c <= '9'; }

        // How many bytes of a thousands separator start at i: za a space, no-break space or narrow
        // no-break space; en a comma.
        std::size_t separator(const std::string_view text, const std::size_t i, const bool za) {
            if (!za) return text[i] == ',' ? 1 : 0;
            if (text[i] == ' ') return 1;
            if (text.substr(i, 2) == "\xC2\xA0") return 2;
            if (text.substr(i, 3) == "\xE2\x80\xAF") return 3;
            return 0;
        }

        // A number as people write it ("R 1 500,00", "$1,500.00") as a plain one ("1500.00"); empty
        // when it isn't one.
        std::string written_number(std::string_view text, const bool za) {
            text = trimmed(text);
            bool negative = false, signed_ = false;
            const auto sign = [&] {
                if (signed_ || text.empty() || (text[0] != '-' && text[0] != '+')) return;
                negative = text[0] == '-';
                signed_ = true;
                text.remove_prefix(1);
            };
            const auto spaces = [&] {
                while (!text.empty()) {
                    if (text[0] == ' ') text.remove_prefix(1);
                    else if (text.starts_with("\xC2\xA0")) text.remove_prefix(2);
                    else if (text.starts_with("\xE2\x80\xAF")) text.remove_prefix(3);
                    else break;
                }
            };
            sign();
            for (const std::string_view currency: {"US$", "ZAR", "EUR", "R", "$", "\xE2\x82\xAC", "\xC2\xA3"}) {
                if (text.starts_with(currency)) {
                    text.remove_prefix(currency.size());
                    spaces();
                    break;
                }
            }
            sign();
            std::string out = negative ? "-" : "";
            std::size_t i = 0, run = 0;
            bool first_run = true, grouped = false;
            while (i < text.size()) {
                if (is_digit(text[i])) {
                    out += text[i++];
                    ++run;
                    continue;
                }
                const std::size_t gap = separator(text, i, za);
                if (gap && run > 0 && i + gap < text.size() && is_digit(text[i + gap])) {
                    if (first_run ? run > 3 : run != 3) return {};
                    first_run = false;
                    grouped = true;
                    run = 0;
                    i += gap;
                    continue;
                }
                break;
            }
            if (run == 0 || (grouped && run != 3)) return {};
            if (i < text.size() && (text[i] == '.' || (za && text[i] == ','))) {
                out += '.';
                const std::size_t from = ++i;
                while (i < text.size() && is_digit(text[i])) out += text[i++];
                if (i == from) return {};
            }
            if (i != text.size() || !is_plain_number(out)) return {};
            return out;
        }

        struct settings {
            const xml_json_options &options;
            const xml_json_filter &filter;
            const xml_json_shape &shape;
            const xml_json_extra &extra;
        };

        void convert(std::string_view xml, const settings &with, int depth, std::string &out, std::string_view rows, std::vector<std::string> *row_out);

        class writer {
        public:
            writer(const settings &with, std::string &out, const bool interned, const int depth)
                : options_(with.options), filter_(with.filter), shape_(with.shape), extra_(with.extra), out_(out), interned_(interned), depth_(depth) {
            }

            // The value of a starting element (the SOAP Body, options.root's element, a row): not a key.
            void top_value(const xmlNode *node) {
                std::string buffer;
                const bool keep = shape_.keep_keys.empty();
                const std::size_t start = out_.size();
                if (!element_value(node, element_key(node, buffer), false, false, keep) || (filter_.strip_empty && empty_value(start)) ||
                    (!keep && !filled_container(start))) {
                    out_.resize(start);
                    out_ += "null";
                }
            }

            // {"Root": value}
            void top_member(const xmlNode *root) {
                std::string buffer;
                const std::size_t start = out_.size();
                const std::string_view name = element_key(root, buffer);
                const std::size_t level = path_.size();
                const bool keep = shape_.keep_keys.empty() || matches(shape_.keep_keys, name, level);
                bool kept = !(!filter_.drop_keys.empty() && matches(filter_.drop_keys, name, level));
                if (kept) {
                    out_ += '{';
                    write_key(name, level);
                    const std::size_t value = out_.size();
                    kept = element_value(root, name, true, false, keep) && !(filter_.strip_empty && empty_value(value)) && (keep || filled_container(value));
                    if (kept) out_ += '}';
                }
                if (!kept) {
                    out_.resize(start);
                    out_ += filter_.strip_empty ? "null" : "{}";
                }
            }

        private:
            // Writes an element's value; false (nothing written) when drop_values leaves it out.
            // key: its key, on the path while its content is written when keyed (a starting element
            // isn't a key). keep: inside a key keep_keys matched (or there are none).
            bool element_value(const xmlNode *node, const std::string_view key, const bool keyed, const bool in_array, const bool keep) {
                if (shape_.max_depth && ++levels_ > shape_.max_depth) throw error{"sc::web: elements nested deeper than " + std::to_string(shape_.max_depth)};
                struct leave {
                    writer &w;
                    bool keyed;
                    ~leave() {
                        if (w.shape_.max_depth) --w.levels_;
                        if (keyed) w.path_.pop_back();
                    }
                } guard{*this, keyed};
                const std::size_t own_level = path_.size(); // the key's parents
                if (keyed) path_.push_back(key);
                const std::size_t level = path_.size(); // its content's parents

                // xsi:nil="true" is null, whatever else it has
                bool attributes = false;
                for (const xmlAttr *at = node->properties; at; at = at->next) {
                    if (is_nil(at)) {
                        std::string joined;
                        if (const auto value = attribute_value(at, joined); value == "true" || value == "1") {
                            out_ += "null";
                            return true;
                        }
                        continue;
                    }
                    if (!attributes && attribute_kept(at, level, keep)) attributes = true;
                }

                // Its text: in place when it's one piece, else joined
                bool elements = false;
                std::string_view text;
                std::string joined;
                bool pieces = false;
                for (const xmlNode *child = node->children; child; child = child->next) {
                    switch (child->type) {
                        case XML_ELEMENT_NODE:
                            if (!elements && element_kept(child, level)) elements = true;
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

                if (elements && !attributes && !has_text && !shape_.unwrap.empty() && matches(shape_.unwrap, key, own_level) && unwrapped(node, level, keep))
                    return true;

                if (!attributes && !elements) {
                    if (has_text) return scalar(text, key, own_level, !in_array, true);
                    out_ += "null";
                    return true;
                }

                out_ += '{';
                bool first = true;
                std::string key_buffer, value_buffer;
                for (const xmlAttr *at = node->properties; at; at = at->next) {
                    if (is_nil(at) || !attribute_kept(at, level, keep)) continue;
                    comma(first);
                    const std::string_view attribute = attribute_key(at, key_buffer);
                    write_key(attribute, level);
                    scalar(attribute_value(at, value_buffer), attribute, level, false, false);
                }
                if (elements) children(node, first, keep);
                const std::string_view text_key = shape_.text_key;
                if (has_text && (filter_.drop_keys.empty() || !matches(filter_.drop_keys, text_key, level)) &&
                    (keep || matches(shape_.keep_keys, text_key, level))) {
                    const std::size_t start = out_.size();
                    const bool was_first = first;
                    comma(first);
                    write_key(text_key, level);
                    const std::size_t value = out_.size();
                    if (!scalar(text, key, own_level, true, true) || (filter_.strip_empty && empty_value(value))) {
                        out_.resize(start);
                        first = was_first;
                    }
                }
                out_ += '}';
                return true;
            }

            // unwrap: an element holding only elements of one key is the array of their values;
            // false (nothing written) when they have more than one key.
            bool unwrapped(const xmlNode *node, const std::size_t level, const bool keep) {
                const xmlNode *first_child = nullptr;
                for (const xmlNode *child = node->children; child; child = child->next) {
                    if (child->type != XML_ELEMENT_NODE || !element_kept(child, level)) continue;
                    if (!first_child) first_child = child;
                    else if (!same_key(child, first_child)) return false;
                }
                std::string buffer;
                const std::string_view name = element_key(first_child, buffer);
                const bool matched = keep || matches(shape_.keep_keys, name, level);
                items(first_child, name, matched);
                return true;
            }

            // The elements with item's key, from item on, as an array.
            void items(const xmlNode *item, const std::string_view name, const bool matched) {
                out_ += '[';
                bool first_item = true;
                const xmlNode *first = item;
                for (; item; item = item->next) {
                    if (item->type != XML_ELEMENT_NODE || !same_key(item, first)) continue;
                    const std::size_t item_start = out_.size();
                    const bool was_first_item = first_item;
                    comma(first_item);
                    const std::size_t item_value = out_.size();
                    element_value(item, name, true, true, matched);
                    if ((filter_.strip_empty && empty_container(item_value)) || (!matched && !filled_container(item_value))) {
                        out_.resize(item_start);
                        first_item = was_first_item;
                    }
                }
                out_ += ']';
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

            // attribute_prefix + name (or prefix:name).
            std::string_view attribute_key(const xmlAttr *at, std::string &buffer) const {
                buffer.assign(shape_.attribute_prefix);
                if (options_.prefixes && at->ns && at->ns->prefix) {
                    buffer.append(view(at->ns->prefix));
                    buffer += ':';
                    buffer.append(view(at->name));
                } else {
                    buffer.append(options_.prefixes ? view(at->name) : local_name(at->name, at->ns));
                }
                return buffer;
            }

            // Whether a key pattern matches key, whose parents are path_[0, level).
            bool pattern_matches(std::string_view pattern, const std::string_view key, std::size_t level) const {
                const bool nocase = extra_.nocase;
                if (pattern.find('/') == std::string_view::npos) return glob(pattern, key, nocase);
                const bool anchored = pattern.starts_with('/');
                if (anchored) pattern.remove_prefix(1);
                auto slash = pattern.rfind('/');
                if (!glob(slash == std::string_view::npos ? pattern : pattern.substr(slash + 1), key, nocase)) return false;
                if (slash == std::string_view::npos) return !anchored || level == 0; // "/key": at the top
                pattern = pattern.substr(0, slash);
                while (true) {
                    slash = pattern.rfind('/');
                    const std::string_view part = slash == std::string_view::npos ? pattern : pattern.substr(slash + 1);
                    if (level == 0 || !glob(part, path_[level - 1], nocase)) return false;
                    --level;
                    if (slash == std::string_view::npos) break;
                    pattern = pattern.substr(0, slash);
                }
                return !anchored || level == 0;
            }

            bool matches(const std::vector<std::string> &patterns, const std::string_view key, const std::size_t level) const {
                return std::any_of(patterns.begin(), patterns.end(), [&](const std::string &pattern) { return pattern_matches(pattern, key, level); });
            }

            void write_key(const std::string_view key, const std::size_t level) {
                std::string_view written = key;
                for (const auto &[pattern, name]: shape_.rename) {
                    if (pattern_matches(pattern, key, level)) {
                        written = name;
                        break;
                    }
                }
                out_ += '"';
                escaped(written);
                out_ += "\":";
            }

            // Whether the attributes setting, drop_keys, keep_keys, drop_values and strip_empty leave an attribute in.
            bool attribute_kept(const xmlAttr *at, const std::size_t level, const bool keep) const {
                if (!shape_.attributes) return false;
                if (filter_.drop_keys.empty() && filter_.drop_values.empty() && !filter_.strip_empty && keep) return true;
                std::string buffer;
                const std::string_view name = attribute_key(at, buffer);
                if (!filter_.drop_keys.empty() && matches(filter_.drop_keys, name, level)) return false;
                if (!keep && !matches(shape_.keep_keys, name, level)) return false;
                if (filter_.drop_values.empty() && !filter_.strip_empty) return true;
                std::string joined;
                std::string_view value = attribute_value(at, joined);
                if (filter_.trim) value = trimmed(value);
                if (listed(filter_.drop_values, value)) return false;
                if (filter_.strip_empty && (value.empty() || listed(filter_.null_values, value))) return false;
                return true;
            }

            // Whether drop_keys leaves an element in.
            bool element_kept(const xmlNode *node, const std::size_t level) const {
                if (filter_.drop_keys.empty()) return true;
                std::string buffer;
                return !matches(filter_.drop_keys, element_key(node, buffer), level);
            }

            static bool empty_value(const std::string_view json) { return json == "null" || json == "\"\"" || json == "{}" || json == "[]"; }
            bool empty_value(const std::size_t start) const { return empty_value(std::string_view{out_}.substr(start)); }
            bool empty_container(const std::size_t start) const {
                const std::string_view json = std::string_view{out_}.substr(start);
                return json == "{}" || json == "[]";
            }
            // An object or array with something in it.
            bool filled_container(const std::size_t start) const {
                const std::string_view json = std::string_view{out_}.substr(start);
                return (json.starts_with('{') || json.starts_with('[')) && json.size() > 2;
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

            bool always_array(const xmlNode *node, const std::string_view name, const std::size_t level) const {
                if (options_.arrays.empty()) return false;
                if (matches(options_.arrays, name, level)) return true;
                return options_.prefixes && matches(options_.arrays, local_name(node->name, node->ns), level);
            }

            // The child elements, grouped by key in the order each key first appears.
            void children(const xmlNode *node, bool &first, const bool keep) {
                std::string buffer;
                const std::size_t level = path_.size();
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
                    if (!filter_.drop_keys.empty() && matches(filter_.drop_keys, name, level)) continue;
                    const bool matched = keep || matches(shape_.keep_keys, name, level);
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
                    write_key(name, level);
                    const std::size_t value = out_.size();
                    bool kept = true;
                    if (repeated || always_array(child, name, level)) items(child, name, matched);
                    else kept = element_value(child, name, true, false, matched);
                    if (!kept || (filter_.strip_empty && empty_value(value)) || (!matched && !filled_container(value))) {
                        out_.resize(start);
                        first = was_first;
                    }
                }
            }

            void comma(bool &first) {
                if (!first) out_ += ',';
                first = false;
            }

            bool string_key(const std::string_view key, const std::size_t level) const {
                return !filter_.string_keys.empty() && matches(filter_.string_keys, key, level);
            }

            bool typed(const std::string_view key, const std::size_t level) const {
                bool typed = filter_.type_keys.empty() ? options_.types : matches(filter_.type_keys, key, level);
                if (typed && !filter_.string_keys.empty() && matches(filter_.string_keys, key, level)) typed = false;
                return typed;
            }

            // Text as a JSON value; false (nothing written) when drop_values leaves it out, which
            // only may_drop allows. key and level: what type_keys and string_keys go by. may_nest:
            // nested_xml may read it as a document.
            bool scalar(std::string_view text, const std::string_view key, const std::size_t level, const bool may_drop, const bool may_nest) {
                if (filter_.trim) text = trimmed(text);
                if (may_drop && !filter_.drop_values.empty() && listed(filter_.drop_values, text)) return false;
                if (!filter_.null_values.empty() && listed(filter_.null_values, text)) {
                    out_ += "null";
                    return true;
                }
                if (may_nest && filter_.nested_xml && depth_ < nested_depth) {
                    if (const std::string_view document = trimmed(text); document.starts_with('<') && nested(document)) return true;
                }
                if (shape_.date_only) {
                    if (const std::string_view date = midnight_date(text); !date.empty()) text = date;
                }
                if (!extra_.boolean_values.empty() && !string_key(key, level) && (extra_.boolean_keys.empty() || matches(extra_.boolean_keys, key, level))) {
                    for (const auto &[value, truth]: extra_.boolean_values) {
                        if (value == text) {
                            out_ += truth ? "true" : "false";
                            return true;
                        }
                    }
                }
                if (!extra_.number_format.empty() && (extra_.number_keys.empty() ? typed(key, level) : matches(extra_.number_keys, key, level) && !string_key(key, level))) {
                    if (const std::string number = written_number(text, extra_.number_format == "za"); !number.empty()) {
                        out_ += number;
                        return true;
                    }
                }
                if ((text == "true" || text == "false" || is_plain_number(text)) && typed(key, level)) {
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
                xml_json_shape shape = shape_;
                shape.pretty = false; // the outer document is indented as a whole
                shape.max_bytes = 0;
                const settings inner{options, filter_, shape, extra_};
                std::string json;
                try {
                    convert(document, inner, depth_ + 1, json, {}, nullptr);
                } catch (const error &) {
                    return false;
                }
                out_ += json;
                return true;
            }

            void escaped(const std::string_view text) { append_escaped(out_, text); }

            const xml_json_options &options_;
            const xml_json_filter &filter_;
            const xml_json_shape &shape_;
            const xml_json_extra &extra_;
            std::string &out_;
            bool interned_;                       // the document's names are in a dictionary
            int depth_;                           // nested_xml: how many documents this one is inside
            std::vector<std::string_view> path_;  // the keys around what's being written
            std::size_t levels_ = 0;              // max_depth: elements open
        };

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

        // The parsed document (never null: throws sc::web::error); context keeps libxml2's last error.
        std::unique_ptr<xmlDoc, document_deleter> parsed(std::string_view xml, const std::string &encoding) {
            initialise();
            // A UTF-8 byte order mark: libxml2 skips it only when it finds the encoding itself
            if (!encoding.empty() && xml.starts_with("\xEF\xBB\xBF")) {
                std::string name = encoding;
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
            std::unique_ptr<xmlDoc, document_deleter> document{xmlCtxtReadMemory(context.get(), xml.data(), static_cast<int>(xml.size()), nullptr,
                                                                                 encoding.empty() ? nullptr : encoding.c_str(), parse_options)};
            if (!document || !xmlDocGetRootElement(document.get())) {
                std::string message = "not XML";
                if (const xmlError *problem = xmlCtxtGetLastError(context.get()); problem && problem->message) {
                    message = std::string{problem->message};
                    while (!message.empty() && (message.back() == '\n' || message.back() == ' ')) message.pop_back();
                    message += " (line " + std::to_string(problem->line) + ")";
                }
                throw error{"sc::web: " + message};
            }
            return document;
        }

        struct reader_deleter {
            void operator()(xmlTextReader *reader) const { xmlFreeTextReader(reader); }
        };

        // libxml2's last error while reading, kept rather than printed.
        struct reader_problem {
            std::string message;
            int line = 0;
        };

#if LIBXML_VERSION >= 21200
        void keep_problem(void *data, const xmlError *problem) {
#else
        void keep_problem(void *data, xmlError *problem) {
#endif
            if (!problem || problem->level < XML_ERR_ERROR) return;
            auto &kept = *static_cast<reader_problem *>(data);
            kept.message = problem->message ? problem->message : "not XML";
            while (!kept.message.empty() && (kept.message.back() == '\n' || kept.message.back() == ' ')) kept.message.pop_back();
            kept.line = problem->line;
        }

        // A stream over the document; problem gets what went wrong.
        std::unique_ptr<xmlTextReader, reader_deleter> streamed(std::string_view xml, const std::string &encoding, reader_problem &problem) {
            initialise();
            if (!encoding.empty() && xml.starts_with("\xEF\xBB\xBF")) {
                std::string name = encoding;
                std::erase(name, '-');
                std::transform(name.begin(), name.end(), name.begin(), [](const unsigned char c) { return static_cast<char>(std::toupper(c)); });
                if (name == "UTF8") xml.remove_prefix(3);
            }
            if (xml.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) throw error{"sc::web: the XML is too large"};
            // As parsed(), less NOERROR/NOWARNING: the handler below keeps errors from being printed
            // (and with NOERROR newer libxml2 wouldn't call it)
            std::unique_ptr<xmlTextReader, reader_deleter> reader{xmlReaderForMemory(xml.data(), static_cast<int>(xml.size()), nullptr,
                                                                                    encoding.empty() ? nullptr : encoding.c_str(),
                                                                                    XML_PARSE_NONET | XML_PARSE_COMPACT)};
            if (!reader) throw error{"sc::web: out of memory"};
            xmlTextReaderSetStructuredErrorHandler(reader.get(), keep_problem, &problem);
            return reader;
        }

        [[noreturn]] void stream_failed(const reader_problem &problem, const bool any_element) {
            if (problem.message.empty()) throw error{any_element ? "sc::web: not XML" : "sc::web: not XML (no root element)"};
            throw error{"sc::web: " + problem.message + " (line " + std::to_string(problem.line) + ")"};
        }

        // Each element rows names, converted and freed as the stream passes it.
        void stream_rows(const std::string_view xml, const settings &with, const std::string_view rows, std::vector<std::string> &row_out) {
            reader_problem problem;
            const auto reader = streamed(xml, with.options.encoding, problem);
            bool any_element = false;
            int status = xmlTextReaderRead(reader.get());
            while (status == 1) {
                if (xmlTextReaderNodeType(reader.get()) == XML_READER_TYPE_ELEMENT) {
                    any_element = true;
                    const xmlNode *node = xmlTextReaderCurrentNode(reader.get());
                    if (node && element_path(node, rows, with.extra.nocase)) {
                        node = xmlTextReaderExpand(reader.get());
                        if (!node) break;
                        std::string row;
                        writer write{with, row, node->doc && node->doc->dict, 0};
                        write.top_value(node);
                        if (!(with.filter.strip_empty && row == "null")) {
                            if (with.extra.sort_keys) row = sorted_json(row);
                            row_out.push_back(with.shape.pretty ? pretty_json(row) : std::move(row));
                        }
                        status = xmlTextReaderNext(reader.get());
                        continue;
                    }
                }
                status = xmlTextReaderRead(reader.get());
            }
            if (status != 0 || !any_element) stream_failed(problem, any_element);
        }

        // The document's JSON into out; with row_out, each element rows names into it instead.
        void convert(const std::string_view xml, const settings &with, const int depth, std::string &out, const std::string_view rows,
                     std::vector<std::string> *row_out) {
            if (with.shape.max_bytes && xml.size() > with.shape.max_bytes)
                throw error{"sc::web: the XML is larger than " + std::to_string(with.shape.max_bytes) + " bytes"};
            if (row_out) {
                stream_rows(xml, with, rows, *row_out);
                return;
            }
            const auto document = parsed(xml, with.options.encoding);
            const xmlNode *root = xmlDocGetRootElement(document.get());
            const bool interned = document->dict != nullptr;

            out.reserve(xml.size());
            writer write{with, out, interned, depth};
            const xmlNode *start = nullptr;
            bool from_root = !with.options.root.empty();
            if (from_root) {
                std::vector<const xmlNode *> found;
                find_elements(root, with.options.root, with.extra.nocase, false, found);
                if (!found.empty()) start = found.front();
                else if (with.shape.root_fallback) from_root = false;
            }
            if (from_root) {
                if (start) write.top_value(start);
                else out = "null";
            } else if (const xmlNode *body = with.options.soap ? soap_body(root) : nullptr) {
                write.top_value(body);
            } else {
                write.top_member(root);
            }
            if (with.extra.sort_keys && depth == 0) out = sorted_json(out);
            if (with.shape.pretty && depth == 0) out = pretty_json(out);
        }

        const xml_json_filter no_filter;
        const xml_json_shape no_shape;
        const xml_json_extra no_extra;

        std::string_view type_of(const std::string_view json) {
            switch (json[0]) {
                case '{': return json.size() == 2 ? "empty" : "object";
                case '[': return json.size() == 2 ? "empty" : "array";
                case '"': return json.size() == 2 ? "empty" : "string";
                case 't':
                case 'f': return "boolean";
                case 'n': return "null";
                default: return "number";
            }
        }

        // The keys in a compact JSON value (as written here) under path.
        void walk_keys(const std::string_view json, std::string &path, std::unordered_map<std::string, std::size_t> &index, std::vector<xml_json_key> &keys) {
            if (json[0] == '[') {
                for (std::size_t i = 1; json[i] != ']';) {
                    const std::size_t end = value_end(json, i);
                    walk_keys(json.substr(i, end - i), path, index, keys);
                    i = end + (json[end] == ',' ? 1 : 0);
                }
                return;
            }
            if (json[0] != '{') return;
            for (std::size_t i = 1; json[i] != '}';) {
                const std::size_t key_end = value_end(json, i);
                const std::size_t end = value_end(json, key_end + 1);
                const std::size_t length = path.size();
                path += '/';
                path += unescaped(json.substr(i + 1, key_end - i - 2));
                const std::string_view value = json.substr(key_end + 1, end - key_end - 1);
                const std::string_view type = type_of(value);
                std::string id = path;
                id += '\0';
                id += type;
                if (const auto [at, added] = index.try_emplace(std::move(id), keys.size()); added) keys.push_back({path, std::string{type}, 1});
                else ++keys[at->second].count;
                walk_keys(value, path, index, keys);
                path.resize(length);
                i = end + (json[end] == ',' ? 1 : 0);
            }
        }
    }

    std::string xml_to_json(const std::string_view xml, const xml_json_options &options, const xml_json_filter &filter, const xml_json_shape &shape,
                            const xml_json_extra &extra) {
        if (!extra.number_format.empty() && extra.number_format != "za" && extra.number_format != "en")
            throw error{"sc::web: number_format must be za or en"};
        std::string out;
        convert(xml, settings{options, filter, shape, extra}, 0, out, {}, nullptr);
        return out;
    }

    std::string xml_to_json(const std::string_view xml, const xml_json_options &options, const xml_json_filter &filter, const xml_json_shape &shape) {
        return xml_to_json(xml, options, filter, shape, no_extra);
    }

    std::string xml_to_json(const std::string_view xml, const xml_json_options &options, const xml_json_filter &filter) {
        return xml_to_json(xml, options, filter, no_shape);
    }

    std::string xml_to_json(const std::string_view xml, const xml_json_options &options) { return xml_to_json(xml, options, no_filter, no_shape); }

    std::vector<std::string> xml_to_json_rows(const std::string_view xml, const std::string_view element, const xml_json_options &options,
                                              const xml_json_filter &filter, const xml_json_shape &shape, const xml_json_extra &extra) {
        if (element.empty()) throw error{"sc::web: rows need an element's name"};
        if (!extra.number_format.empty() && extra.number_format != "za" && extra.number_format != "en")
            throw error{"sc::web: number_format must be za or en"};
        std::vector<std::string> rows;
        std::string unused;
        convert(xml, settings{options, filter, shape, extra}, 0, unused, element, &rows);
        return rows;
    }

    std::vector<std::string> xml_to_json_rows(const std::string_view xml, const std::string_view element, const xml_json_options &options,
                                              const xml_json_filter &filter, const xml_json_shape &shape) {
        return xml_to_json_rows(xml, element, options, filter, shape, no_extra);
    }

    std::optional<std::string> xml_value(const std::string_view xml, const std::string_view path, const xml_json_options &options,
                                         const xml_json_filter &filter, const xml_json_extra &extra) {
        std::string_view elements = path, attribute;
        if (const auto slash = path.rfind('/'); path.substr(slash == std::string_view::npos ? 0 : slash + 1).starts_with('@')) {
            attribute = path.substr(slash == std::string_view::npos ? 1 : slash + 2);
            elements = slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
        }
        if (path.empty() || (elements.empty() && attribute.empty()) || elements == "/") throw error{"sc::web: a value needs a path"};
        const auto value = [&](std::string_view text) -> std::optional<std::string> {
            if (filter.trim) text = trimmed(text);
            if (is_blank(text) || listed(filter.null_values, text)) return std::nullopt;
            return std::string{text};
        };
        reader_problem problem;
        const auto reader = streamed(xml, options.encoding, problem);
        bool any_element = false;
        int status = xmlTextReaderRead(reader.get());
        for (; status == 1; status = xmlTextReaderRead(reader.get())) {
            if (xmlTextReaderNodeType(reader.get()) != XML_READER_TYPE_ELEMENT) continue;
            any_element = true;
            const xmlNode *node = xmlTextReaderCurrentNode(reader.get());
            if (!node || (!elements.empty() && !element_path(node, elements, extra.nocase))) continue;
            if (!attribute.empty()) {
                for (const xmlAttr *at = node->properties; at; at = at->next) {
                    if (is_xsi(at) || !glob(attribute, local_name(at->name, at->ns), extra.nocase)) continue;
                    std::string joined;
                    return value(attribute_value(at, joined));
                }
                continue;
            }
            for (const xmlAttr *at = node->properties; at; at = at->next) {
                std::string joined;
                if (is_nil(at)) {
                    if (const auto nil = attribute_value(at, joined); nil == "true" || nil == "1") return std::nullopt;
                }
            }
            node = xmlTextReaderExpand(reader.get());
            if (!node) break;
            xmlChar *content = xmlNodeGetContent(node);
            std::optional<std::string> found = value(view(content));
            xmlFree(content);
            return found;
        }
        if (status != 0 || !any_element) stream_failed(problem, any_element);
        return std::nullopt;
    }

    std::vector<xml_json_key> xml_json_keys(const std::string_view xml, const xml_json_options &options, const xml_json_filter &filter,
                                            const xml_json_shape &shape, const xml_json_extra &extra) {
        xml_json_shape compact = shape;
        compact.pretty = false;
        const std::string json = xml_to_json(xml, options, filter, compact, extra);
        std::vector<xml_json_key> keys;
        std::unordered_map<std::string, std::size_t> index;
        std::string path;
        walk_keys(json, path, index, keys);
        return keys;
    }

    std::string xml_json_error(std::string_view message) {
        if (message.starts_with("sc::web: ")) message.remove_prefix(9);
        std::string out = "{\"error\":\"";
        append_escaped(out, message);
        out += "\"}";
        return out;
    }

    bool is_xml(const std::string_view xml, const std::string &encoding) noexcept {
        try {
            (void) parsed(xml, encoding);
            return true;
        } catch (...) {
            return false;
        }
    }
}
