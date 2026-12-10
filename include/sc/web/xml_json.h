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

    /// What xml_to_json() leaves out or changes as it writes (sc-web 3.3). A separate struct, so
    /// xml_json_options keeps its layout. Patterns ("keys") take * (any run) and ? (one character)
    /// and match a whole JSON key: "@name" for an attribute, the element's name (with its prefix when
    /// options.prefixes is on), "#text".
    struct xml_json_filter {
        /// Leave out every key whose value is null, "", {} or [] (xsi:nil="true" elements included),
        /// at every level, and so any object or array that becomes empty. In an array only {} and []
        /// items go: null and "" items keep their place. The whole document becomes null when
        /// nothing is left.
        bool strip_empty = false;
        /// Leave out the keys these patterns match, e.g. {"*FieldSpecified", "@type"}.
        std::vector<std::string> drop_keys;
        /// Leave out keys whose text is exactly one of these, e.g. {"0001-01-01T00:00:00"}. Array
        /// items stay.
        std::vector<std::string> drop_values;
        /// Text that is exactly one of these becomes null (array items too).
        std::vector<std::string> null_values;
        /// Remove spaces, tabs and line breaks around text and attribute values.
        bool trim = false;
        /// An element's text that is itself an XML document (escaped XML in a reply) becomes its
        /// JSON, converted with the same options and filter (but not options.root), up to four
        /// levels deep. Text that doesn't parse stays text.
        bool nested_xml = false;
        /// Only text under keys these patterns match is typed, as options.types does, whatever
        /// options.types says. An element's "#text" goes by the element's name.
        std::vector<std::string> type_keys;
        /// Text under keys these patterns match is never typed (codes with leading zeros, say).
        std::vector<std::string> string_keys;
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

    /// The same, with the filter applied while it's written (one pass, nothing parsed twice).
    ///
    ///     sc::web::xml_json_filter f;
    ///     f.strip_empty = true;
    ///     f.drop_keys = {"*Specified"};
    ///     sc::web::xml_to_json("<a><b/><cSpecified>true</cSpecified><d>1</d></a>", {}, f);   // {"a":{"d":"1"}}
    [[nodiscard]] std::string xml_to_json(std::string_view xml, const xml_json_options &options, const xml_json_filter &filter);
}
