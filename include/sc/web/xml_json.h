#pragma once

#include <sc/web/xml.h>

#include <string>
#include <string_view>
#include <vector>

namespace sc::web {
    /// How xml_to_json() reads a document. Every front end (sc-phplib's SC\Xml, sc-pglib's
    /// sc_xml_to_jsonb) takes the same settings under the same names.
    struct xml_json_options {
        /// A SOAP Envelope (1.1 or 1.2) gives its Body's value: the Header and the Envelope go.
        bool soap = true;
        /// Start at the first element with this local name (document order, any depth): the result
        /// is its value, or null when there's none. Empty: the whole document (or its SOAP Body).
        std::string root;
        /// Elements (local names) that are always arrays, even when there's one of them.
        std::vector<std::string> arrays;
        /// Text that is exactly true or false becomes a JSON boolean, and a plain decimal number
        /// (-?(0|[1-9][0-9]*)(.[0-9]+)?, not -0) a JSON number, as written. Off: everything is a
        /// string, so codes such as "04012345" keep their leading zeros.
        bool types = false;
        /// Keep namespace prefixes in names ("a:Name"); off, they go ("Name").
        bool prefixes = false;
        /// The text's encoding, whatever its declaration says ("UTF-8" for a database's text). Empty:
        /// as declared (or detected), UTF-8 without a declaration.
        std::string encoding;
    };

    /// XML as compact JSON text: no white space, keys in a fixed order, numbers as written, so the
    /// same document and options always give the same bytes.
    ///
    ///  - The document is {"Root": value} (a SOAP Envelope: its Body's value; options.root: that
    ///    element's value).
    ///  - An element's value is null when it's empty (no attributes, no child elements, nothing but
    ///    white space as text) or has xsi:nil="true"; its text, as written, when that's all it has;
    ///    otherwise an object: "@attribute" for each attribute in document order (xmlns
    ///    declarations and xsi:nil left out), then each child element's name in the order it first
    ///    appears (an array when it appears more than once, or is listed in options.arrays), then
    ///    "#text" for its text when that isn't only white space.
    ///  - Strings are escaped as JSON needs (" \ and control characters) and nothing else: UTF-8
    ///    stays as it is, "/" isn't escaped.
    ///
    /// Throws sc::web::error for text that isn't well-formed XML, as document::parse() does.
    /// Nothing is ever fetched (no network, no external DTD or entity).
    ///
    ///     sc::web::xml_to_json(R"(<a x="1"><b>2</b><b/></a>)");   // {"a":{"@x":"1","b":["2",null]}}
    [[nodiscard]] std::string xml_to_json(std::string_view xml, const xml_json_options &options = {});
}
