#pragma once

#include <stdexcept>

namespace sc::web {
    /// Text that can't be read: XML that isn't well-formed (xml_json.h), JSON json_to_xml() can't
    /// write, or PHP serialize() text it doesn't take (php_serialize.h). what() says where.
    class error : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };
}
