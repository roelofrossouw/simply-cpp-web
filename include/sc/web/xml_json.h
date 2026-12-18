#pragma once

#include <sc/web/error.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sc::web {
    /// How xml_to_json() reads a document. Every front end (sc-phplib's SC\Xml, sc-pglib's
    /// sc_xml_to_jsonb) takes the same settings under the same names.
    struct xml_json_options {
        /// A SOAP Envelope (1.1 or 1.2) gives its Body's value: the Header and the Envelope go.
        bool soap = true;
        /// Start at the first element with this local name (document order, any depth): the result
        /// is its value, or null when there's none. Empty: the whole document (or its SOAP Body).
        /// Since 3.4 also a path of local names, "Result/response" (its parents' names, any depth)
        /// or "/Envelope/Body/R" (from the document's root element), each part with * and ?.
        std::string root;
        /// Elements that are always arrays, even when there's one of them: local names, or (since
        /// 3.4) key patterns as xml_json_filter describes them.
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
    /// options.prefixes is on), "#text". Since 3.4 a pattern with / matches the key's path, as written
    /// before any renaming: "Vehicle/Owner" is an Owner key inside a Vehicle key, at any depth, and
    /// "/R/Id" starts at the top (array items add no part).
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

    /// More of what xml_to_json() does as it writes (sc-web 3.4); a struct of its own, so the
    /// others keep their layout. Key patterns as xml_json_filter describes them.
    struct xml_json_shape {
        /// options.root not found: convert as if there were no root, instead of giving null.
        bool root_fallback = false;
        /// Keep only keys these patterns match (all of their value), and the objects and arrays on
        /// the way to them; everything else goes.
        std::vector<std::string> keep_keys;
        /// An element these patterns match whose content is only elements of one name becomes the
        /// array of their values: {"Vehicles":{"Vehicle":[...]}} is {"Vehicles":[...]}.
        std::vector<std::string> unwrap;
        /// Key pattern -> the key written instead (the first that matches). Other patterns still
        /// see the names as they were.
        std::vector<std::pair<std::string, std::string>> rename;
        /// What starts an attribute's key, and the key of text beside elements.
        std::string attribute_prefix = "@";
        std::string text_key = "#text";
        /// false: attributes are left out altogether.
        bool attributes = true;
        /// A date and time at midnight (2024-05-01T00:00:00, with .000, Z or +02:00 too) is the date.
        bool date_only = false;
        /// Indented, as PHP's JSON_PRETTY_PRINT writes (four spaces, "key": value).
        bool pretty = false;
        /// Above this many bytes of XML, or elements nested deeper than this, throw sc::web::error
        /// (0: no limit of its own; libxml2 still stops at 256 levels).
        std::size_t max_bytes = 0;
        std::size_t max_depth = 0;
    };

    /// Still more (sc-web 3.5), a struct of its own so the others keep their layout.
    struct xml_json_extra {
        /// Every pattern (keys, root, rows' element, value's path) ignores ASCII case.
        bool nocase = false;
        /// Text -> true or false, e.g. {{"Y", true}, {"N", false}}; only under boolean_keys when
        /// there are any, never under string_keys.
        std::vector<std::pair<std::string, bool>> boolean_values;
        std::vector<std::string> boolean_keys;
        /// Numbers as people write them, read under number_keys: "za" (spaces between thousands,
        /// a decimal comma, or a point when there's no comma: "R 1 500,00" is 1500.00) or "en"
        /// (commas between thousands, a decimal point: "$1,500.00" is 1500.00). A currency symbol
        /// (R, ZAR, $, US$, EUR, €, £) and a leading + go. Text that still isn't a plain number
        /// stays text.
        std::string number_format;
        std::vector<std::string> number_keys;
        /// Objects' keys in jsonb's order (shorter first, then by bytes), one of each (the last),
        /// so the text hashes as the stored jsonb would.
        bool sort_keys = false;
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
    /// Throws sc::web::error for text that isn't well-formed XML, saying what and on which line.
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

    /// The same, shaped (sc-web 3.4).
    [[nodiscard]] std::string xml_to_json(std::string_view xml, const xml_json_options &options, const xml_json_filter &filter,
                                          const xml_json_shape &shape);

    /// The same, with xml_json_extra (sc-web 3.5).
    [[nodiscard]] std::string xml_to_json(std::string_view xml, const xml_json_options &options, const xml_json_filter &filter,
                                          const xml_json_shape &shape, const xml_json_extra &extra);

    /// Every element element names (a local name or a path, as options.root takes; not looking
    /// inside one found), each as the JSON of its value, in document order: one row for each
    /// <TxInfAndSts> of a pain.002 report, say. With strip_empty, values that come out null are left
    /// out. options.root is not used. Throws sc::web::error as xml_to_json() does.
    [[nodiscard]] std::vector<std::string> xml_to_json_rows(std::string_view xml, std::string_view element, const xml_json_options &options = {},
                                                            const xml_json_filter &filter = {}, const xml_json_shape &shape = {});

    /// The same, with xml_json_extra (sc-web 3.5). Read as a stream: each element found is
    /// converted and freed before the next, so a large document never sits in memory whole (a
    /// mistake after the last row still throws).
    [[nodiscard]] std::vector<std::string> xml_to_json_rows(std::string_view xml, std::string_view element, const xml_json_options &options,
                                                            const xml_json_filter &filter, const xml_json_shape &shape, const xml_json_extra &extra);

    /// The text of the first element path names ("Result/VinOrChassis", "/Envelope/Body/R/Id",
    /// as options.root takes), or of its attribute ("Vehicle/@n"): all the text inside, entities
    /// decoded (filter.trim: without the white space around it). Empty (nothing but white space),
    /// xsi:nil="true" or not there: nullopt. Read as a stream that stops at the first match, so
    /// the rest of the document is neither read nor checked. Throws sc::web::error for XML that
    /// isn't well-formed before that point.
    [[nodiscard]] std::optional<std::string> xml_value(std::string_view xml, std::string_view path, const xml_json_options &options = {},
                                                       const xml_json_filter &filter = {}, const xml_json_extra &extra = {});

    /// One key path of a document's JSON: "/R/Vehicle/Make" (array items add no part), what its
    /// value is ("object", "array", "string", "number", "boolean", "null", or "empty" for "", {}
    /// and []), and how often it's there.
    struct xml_json_key {
        std::string path;
        std::string type;
        std::size_t count = 0;
    };

    /// The keys of xml_to_json()'s JSON for this document and settings, in the order first seen:
    /// over a table, which keys there are, how often, and how often empty.
    [[nodiscard]] std::vector<xml_json_key> xml_json_keys(std::string_view xml, const xml_json_options &options = {}, const xml_json_filter &filter = {},
                                                          const xml_json_shape &shape = {}, const xml_json_extra &extra = {});

    /// {"error":"..."}: the message (without "sc::web: ") as JSON, for a batch that keeps why a
    /// document couldn't be read.
    [[nodiscard]] std::string xml_json_error(std::string_view message);

    /// Whether the text is well-formed XML with a root element (encoding as xml_json_options has it).
    /// Never throws.
    [[nodiscard]] bool is_xml(std::string_view xml, const std::string &encoding = {}) noexcept;

    /// How json_to_xml() writes a document.
    struct json_xml_options {
        /// The root element's name. Empty: the JSON must be an object with one key (not an
        /// attribute or text key), which is the root, unless soap is on.
        std::string root;
        /// Wrap it in a SOAP 1.1 Envelope's Body (as soap:Envelope); then the object may have several keys.
        bool soap = false;
        /// A default namespace (xmlns="...") on the top element(s).
        std::string ns;
        /// Start with <?xml version="1.0" encoding="UTF-8"?>.
        bool declaration = true;
        /// null as xsi:nil="true" (with its namespace on that element); false: an empty element.
        bool nil = false;
        /// As xml_json_shape's: which keys are attributes, and which is text beside elements.
        std::string attribute_prefix = "@";
        std::string text_key = "#text";
        /// Indented by two spaces (elements that hold text beside elements stay on one line).
        bool pretty = false;
    };

    /// JSON as XML, the way xml_to_json() reads it back: an object's keys are elements in order,
    /// "@name" attributes, "#text" text; an array repeats its key's element; null an empty element;
    /// numbers as written (2.50 stays 2.50), true and false as text. Throws sc::web::error for text
    /// that isn't JSON, a key that isn't an XML name, an array directly in an array, or a character
    /// XML 1.0 can't hold.
    ///
    ///     sc::web::json_to_xml(R"({"a":{"@x":"1","b":["2",null]}})", {.declaration = false});   // <a x="1"><b>2</b><b/></a>
    [[nodiscard]] std::string json_to_xml(std::string_view json, const json_xml_options &options = {});
}
