#pragma once

#include <sc/web/xml.h> // sc::web::error

#include <string>
#include <string_view>

namespace sc::web {
    /// PHP's serialize() format as JSON text, as json_encode() would have it: arrays whose keys are
    /// 0, 1, 2 ... in order are JSON arrays, other arrays and objects JSON objects (an object's
    /// private and protected property names without their markers), integers and floats numbers
    /// (floats in the shortest form that reads back the same), strings strings. Throws
    /// sc::web::error for anything else (references, enums, custom serialisation, NAN, INF), for
    /// text that isn't serialize()'s and for a string that isn't valid UTF-8.
    ///
    ///     sc::web::php_unserialize_json(R"(a:2:{i:0;s:1:"x";i:1;b:1;})");   // ["x",true]
    [[nodiscard]] std::string php_unserialize_json(std::string_view serialized);
}
