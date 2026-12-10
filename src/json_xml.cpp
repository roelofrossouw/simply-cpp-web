// JSON as XML (xml_json.h: json_to_xml), the way xml_to_json() reads it back. nlohmann's SAX parser
// builds a small tree (a decimal number keeps the text it was written with), which is then written
// as XML text by hand.

#include <sc/web/xml_json.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sc::web {
    namespace {
        struct value {
            enum class kind { null, boolean, number, string, object, array } type = kind::null;
            std::string text; // a boolean, number or string's text
            std::vector<std::pair<std::string, value>> members;
            std::vector<value> items;
        };

        // nlohmann's SAX events into a value tree.
        class builder final : public nlohmann::json::json_sax_t {
        public:
            explicit builder(value &root) : root_(root) {}

            bool null() override { return add({}); }
            bool boolean(const bool b) override { return add(scalar(value::kind::boolean, b ? "true" : "false")); }
            bool number_integer(const number_integer_t n) override { return add(scalar(value::kind::number, std::to_string(n))); }
            bool number_unsigned(const number_unsigned_t n) override { return add(scalar(value::kind::number, std::to_string(n))); }
            bool number_float(number_float_t, const string_t &text) override { return add(scalar(value::kind::number, text)); }
            bool string(string_t &text) override { return add(scalar(value::kind::string, std::move(text))); }
            bool binary(binary_t &) override { return false; }
            bool start_object(std::size_t) override { return open(value::kind::object); }
            bool key(string_t &name) override {
                key_ = std::move(name);
                return true;
            }
            bool end_object() override {
                stack_.pop_back();
                return true;
            }
            bool start_array(std::size_t) override { return open(value::kind::array); }
            bool end_array() override {
                stack_.pop_back();
                return true;
            }
            bool parse_error(std::size_t, const std::string &, const nlohmann::json::exception &problem) override {
                message_ = problem.what();
                return false;
            }

            const std::string &message() const { return message_; }

        private:
            static value scalar(const value::kind type, std::string text) {
                value v;
                v.type = type;
                v.text = std::move(text);
                return v;
            }

            // Adds v where it goes: the root, the open object under the last key, or the open array.
            value *place(value v) {
                if (stack_.empty()) {
                    root_ = std::move(v);
                    return &root_;
                }
                value &parent = *stack_.back();
                if (parent.type == value::kind::object) {
                    parent.members.emplace_back(std::move(key_), std::move(v));
                    return &parent.members.back().second;
                }
                parent.items.push_back(std::move(v));
                return &parent.items.back();
            }

            bool add(value v) {
                place(std::move(v));
                return true;
            }

            bool open(const value::kind type) {
                value v;
                v.type = type;
                stack_.push_back(place(std::move(v)));
                return true;
            }

            value &root_;
            std::vector<value *> stack_; // the open objects and arrays; a parent never grows while a child is open
            std::string key_;
            std::string message_;
        };

        // An XML 1.0 name: a letter, _ or : first (or any non-ASCII byte), then those, digits, - and . too.
        bool is_name(const std::string_view name) {
            if (name.empty()) return false;
            for (std::size_t i = 0; i < name.size(); ++i) {
                const auto c = static_cast<unsigned char>(name[i]);
                const bool start = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == ':' || c >= 0x80;
                if (start || (i > 0 && ((c >= '0' && c <= '9') || c == '-' || c == '.'))) continue;
                return false;
            }
            return true;
        }

        class xml_writer {
        public:
            explicit xml_writer(const json_xml_options &options) : options_(options) {}

            std::string out;

            // <name>...</name> for v (an array: one for each item).
            void element(const std::string_view name, const value &v, const int depth, const std::string_view extra = {}) {
                if (v.type == value::kind::array) {
                    for (const value &item: v.items) {
                        if (item.type == value::kind::array) throw error{"sc::web: an array directly in an array has no element name (" + std::string{name} + ")"};
                        element(name, item, depth, extra);
                    }
                    return;
                }
                if (!is_name(name)) throw error{"sc::web: \"" + std::string{name} + "\" isn't an XML name"};
                indent(depth);
                out += '<';
                out += name;
                out += extra;
                switch (v.type) {
                    case value::kind::null:
                        if (options_.nil) out += R"( xmlns:i="http://www.w3.org/2001/XMLSchema-instance" i:nil="true")";
                        out += "/>";
                        return;
                    case value::kind::boolean:
                    case value::kind::number:
                    case value::kind::string:
                        if (v.text.empty()) {
                            out += "/>";
                            return;
                        }
                        out += '>';
                        escaped(v.text, false);
                        break;
                    case value::kind::object: {
                        bool has_elements = false, has_text = false;
                        for (const auto &[key, member]: v.members) {
                            if (attribute(key)) {
                                if (member.type == value::kind::null) continue;
                                if (member.type == value::kind::object || member.type == value::kind::array)
                                    throw error{"sc::web: attribute " + key + " isn't text"};
                                const std::string_view attribute_name = std::string_view{key}.substr(options_.attribute_prefix.size());
                                if (!is_name(attribute_name)) throw error{"sc::web: \"" + std::string{attribute_name} + "\" isn't an XML name"};
                                out += ' ';
                                out += attribute_name;
                                out += "=\"";
                                escaped(member.text, true);
                                out += '"';
                            } else if (key == options_.text_key) {
                                if (member.type == value::kind::object || member.type == value::kind::array)
                                    throw error{"sc::web: " + key + " isn't text"};
                                if (member.type != value::kind::null && !member.text.empty()) has_text = true;
                            } else {
                                has_elements = true;
                            }
                        }
                        if (!has_elements && !has_text) {
                            out += "/>";
                            return;
                        }
                        out += '>';
                        const bool indented = options_.pretty && depth >= 0 && has_elements && !has_text;
                        for (const auto &[key, member]: v.members) {
                            if (attribute(key)) continue;
                            if (key == options_.text_key) {
                                if (member.type != value::kind::null) escaped(member.text, false);
                            } else {
                                element(key, member, indented ? depth + 1 : -1);
                            }
                        }
                        if (indented) indent(depth);
                        break;
                    }
                    case value::kind::array:
                        break;
                }
                out += "</";
                out += name;
                out += '>';
            }

            // A new line and two spaces a level, when indenting (depth -1: inline).
            void indent(const int depth) {
                if (!options_.pretty || depth < 0) return;
                if (!out.empty()) out += '\n';
                out.append(static_cast<std::size_t>(depth) * 2, ' ');
            }

        private:
            bool attribute(const std::string &key) const {
                return !options_.attribute_prefix.empty() && key.size() > options_.attribute_prefix.size() && key.starts_with(options_.attribute_prefix);
            }

            // & < > (and " in an attribute) as references; a character XML 1.0 can't hold throws.
            void escaped(const std::string_view text, const bool in_attribute) {
                for (const char ch: text) {
                    const auto c = static_cast<unsigned char>(ch);
                    switch (ch) {
                        case '&': out += "&amp;"; break;
                        case '<': out += "&lt;"; break;
                        case '>': out += "&gt;"; break;
                        case '"':
                            if (in_attribute) out += "&quot;";
                            else out += ch;
                            break;
                        case '\t':
                        case '\n':
                        case '\r':
                            if (in_attribute) {
                                out += "&#";
                                out += std::to_string(c);
                                out += ';';
                            } else {
                                out += ch;
                            }
                            break;
                        default:
                            if (c < 0x20) throw error{"sc::web: a control character (" + std::to_string(c) + ") XML 1.0 can't hold"};
                            out += ch;
                    }
                }
            }

            const json_xml_options &options_;
        };
    }

    std::string json_to_xml(const std::string_view json, const json_xml_options &options) {
        value root;
        builder build{root};
        bool ok = false;
        try {
            ok = nlohmann::json::sax_parse(json, &build);
        } catch (const nlohmann::json::exception &problem) {
            throw error{std::string{"sc::web: not JSON: "} + problem.what()};
        }
        if (!ok) throw error{"sc::web: not JSON" + (build.message().empty() ? std::string{} : ": " + build.message())};

        xml_writer write{options};
        if (options.declaration) write.out += R"(<?xml version="1.0" encoding="UTF-8"?>)";
        const std::string ns = options.ns.empty() ? std::string{} : " xmlns=\"" + options.ns + "\"";
        if (options.soap) {
            write.indent(0);
            write.out += R"(<soap:Envelope xmlns:soap="http://schemas.xmlsoap.org/soap/envelope/">)";
            write.indent(1);
            write.out += "<soap:Body>";
            if (!options.root.empty()) {
                write.element(options.root, root, 2, ns);
            } else {
                if (root.type != value::kind::object) throw error{"sc::web: a SOAP Body's JSON is an object (or give a root)"};
                for (const auto &[key, member]: root.members) write.element(key, member, 2, ns);
            }
            write.indent(1);
            write.out += "</soap:Body>";
            write.indent(0);
            write.out += "</soap:Envelope>";
            return write.out;
        }
        if (!options.root.empty()) {
            write.element(options.root, root, 0, ns);
            return write.out;
        }
        if (root.type != value::kind::object || root.members.size() != 1 || root.members.front().second.type == value::kind::array)
            throw error{"sc::web: the JSON needs one key for the root element (or give a root)"};
        write.element(root.members.front().first, root.members.front().second, 0, ns);
        return write.out;
    }
}
