// PHP's serialize() format read as JSON text (php_serialize.h). One pass over the text, JSON written
// as it goes; an array is written as an object and its keys taken out again when they turn out to be
// 0, 1, 2 ... (a list).

#include <sc/web/php_serialize.h>

#include <charconv>
#include <cmath>
#include <cstring>
#include <system_error>
#include <utility>
#include <vector>

namespace sc::web {
    namespace {
        bool valid_utf8(const std::string_view text) {
            std::size_t i = 0;
            const std::size_t size = text.size();
            while (i < size) {
                const auto c = static_cast<unsigned char>(text[i]);
                if (c < 0x80) {
                    ++i;
                    continue;
                }
                std::size_t length;
                char32_t code;
                if (c >= 0xc2 && c <= 0xdf) {
                    length = 2;
                    code = c & 0x1f;
                } else if (c >= 0xe0 && c <= 0xef) {
                    length = 3;
                    code = c & 0x0f;
                } else if (c >= 0xf0 && c <= 0xf4) {
                    length = 4;
                    code = c & 0x07;
                } else {
                    return false;
                }
                if (i + length > size) return false;
                for (std::size_t k = 1; k < length; ++k) {
                    const auto next = static_cast<unsigned char>(text[i + k]);
                    if ((next & 0xc0) != 0x80) return false;
                    code = (code << 6) | (next & 0x3f);
                }
                if ((length == 3 && (code < 0x800 || (code >= 0xd800 && code <= 0xdfff))) || (length == 4 && (code < 0x10000 || code > 0x10ffff)))
                    return false;
                i += length;
            }
            return true;
        }

        class reader {
        public:
            explicit reader(const std::string_view text) : text_(text) {
            }

            std::string run() {
                out_.reserve(text_.size());
                value(0);
                if (at_ != text_.size()) fail("text after the value");
                return std::move(out_);
            }

        private:
            [[noreturn]] void fail(const std::string &what) const {
                throw error{"sc::web: not PHP serialize() text: " + what + " (at byte " + std::to_string(at_) + ")"};
            }

            char peek() const { return at_ < text_.size() ? text_[at_] : '\0'; }

            void expect(const char c) {
                if (peek() != c) fail(std::string{"expected '"} + c + "'");
                ++at_;
            }

            // Text up to (not including) the next stop character, which is skipped.
            std::string_view until(const char stop) {
                const std::size_t end = text_.find(stop, at_);
                if (end == std::string_view::npos) fail(std::string{"no '"} + stop + "'");
                const std::string_view token = text_.substr(at_, end - at_);
                at_ = end + 1;
                return token;
            }

            std::size_t count(const char stop) {
                const std::string_view digits = until(stop);
                std::size_t n = 0;
                const auto [end, problem] = std::from_chars(digits.data(), digits.data() + digits.size(), n);
                if (problem != std::errc{} || end != digits.data() + digits.size() || digits.empty()) fail("a bad length");
                return n;
            }

            // An integer as JSON writes it: an optional '-', digits without leading zeros.
            void integer(std::string_view digits) {
                bool negative = false;
                if (!digits.empty() && (digits.front() == '-' || digits.front() == '+')) {
                    negative = digits.front() == '-';
                    digits.remove_prefix(1);
                }
                if (digits.empty() || digits.find_first_not_of("0123456789") != std::string_view::npos) fail("a bad integer");
                while (digits.size() > 1 && digits.front() == '0') digits.remove_prefix(1);
                if (negative && digits != "0") out_ += '-';
                out_ += digits;
            }

            void floating(const std::string_view digits) {
                double number = 0;
                const auto [end, problem] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
                if (problem != std::errc{} || end != digits.data() + digits.size()) {
                    if (digits == "INF" || digits == "-INF" || digits == "NAN") fail("INF and NAN aren't JSON");
                    fail("a bad float");
                }
                if (!std::isfinite(number)) fail("INF and NAN aren't JSON");
                char buffer[64];
                const auto written = std::to_chars(buffer, buffer + sizeof buffer, number);
                out_.append(buffer, written.ptr);
            }

            std::string_view bytes() {
                const std::size_t length = count(':');
                expect('"');
                if (at_ + length > text_.size()) fail("a string longer than the text");
                const std::string_view s = text_.substr(at_, length);
                at_ += length;
                expect('"');
                return s;
            }

            void string(const std::string_view s) {
                if (!valid_utf8(s)) fail("a string that isn't UTF-8");
                static constexpr char hex[] = "0123456789abcdef";
                out_ += '"';
                std::size_t start = 0;
                for (std::size_t i = 0; i < s.size(); ++i) {
                    const auto c = static_cast<unsigned char>(s[i]);
                    if (c >= 0x20 && c != '"' && c != '\\') continue;
                    out_.append(s.substr(start, i - start));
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
                out_.append(s.substr(start));
                out_ += '"';
            }

            // The members of an array or object: n keys and values between { and }.
            void members(const std::size_t n, const bool object, const int depth) {
                expect('{');
                const std::size_t open = out_.size();
                out_ += '{';
                bool list = !object;
                std::vector<std::pair<std::size_t, std::size_t>> keys; // where each "key": is in out_, and its length
                if (list) keys.reserve(n);
                for (std::size_t i = 0; i < n; ++i) {
                    if (i) out_ += ',';
                    const std::size_t key_start = out_.size();
                    const char type = peek();
                    if (type == 'i') {
                        at_ += 2;
                        const std::string_view digits = until(';');
                        if (list && digits != std::to_string(i)) list = false;
                        out_ += '"';
                        integer(digits);
                        out_ += '"';
                    } else if (type == 's') {
                        ++at_;
                        expect(':');
                        std::string_view name = bytes();
                        expect(';');
                        // A private property is "\0Class\0name", a protected one "\0*\0name"
                        if (object && !name.empty() && name.front() == '\0') {
                            if (const auto second = name.find('\0', 1); second != std::string_view::npos) name.remove_prefix(second + 1);
                        }
                        list = false;
                        string(name);
                    } else {
                        fail("a key that isn't an integer or a string");
                    }
                    out_ += ':';
                    if (list) keys.emplace_back(key_start, out_.size() - key_start);
                    value(depth + 1);
                }
                expect('}');
                out_ += '}';
                if (!list) return;
                // 0, 1, 2 ...: a JSON array. Take the keys out, front to back, in place.
                out_[open] = '[';
                out_.back() = ']';
                std::size_t write = keys.empty() ? out_.size() : keys.front().first;
                for (std::size_t k = 0; k < keys.size(); ++k) {
                    const std::size_t from = keys[k].first + keys[k].second;
                    const std::size_t to = k + 1 < keys.size() ? keys[k + 1].first : out_.size();
                    std::memmove(out_.data() + write, out_.data() + from, to - from);
                    write += to - from;
                }
                out_.resize(write);
            }

            void value(const int depth) {
                if (depth > 512) fail("nested too deeply");
                const char type = peek();
                if (type == '\0') fail("the text ends");
                ++at_;
                switch (type) {
                    case 'N':
                        expect(';');
                        out_ += "null";
                        return;
                    case 'b': {
                        expect(':');
                        const std::string_view flag = until(';');
                        if (flag == "0") out_ += "false";
                        else if (flag == "1") out_ += "true";
                        else fail("a bad boolean");
                        return;
                    }
                    case 'i':
                        expect(':');
                        integer(until(';'));
                        return;
                    case 'd':
                        expect(':');
                        floating(until(';'));
                        return;
                    case 's': {
                        expect(':');
                        const std::string_view s = bytes();
                        expect(';');
                        string(s);
                        return;
                    }
                    case 'a': {
                        expect(':');
                        const std::size_t n = count(':');
                        members(n, false, depth);
                        return;
                    }
                    case 'O': {
                        expect(':');
                        static_cast<void>(bytes()); // the class
                        expect(':');
                        const std::size_t n = count(':');
                        members(n, true, depth);
                        return;
                    }
                    default:
                        --at_;
                        fail(std::string{"'"} + type + "' values aren't read (references, enums, custom serialisation)");
                }
            }

            std::string_view text_;
            std::size_t at_ = 0;
            std::string out_;
        };
    }

    std::string php_unserialize_json(const std::string_view serialized) { return reader{serialized}.run(); }
}
