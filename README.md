# simply-cpp-web

C++20 web formats: XML as JSON and JSON back as XML on [libxml2](https://gitlab.gnome.org/GNOME/libxml2)
(the parser PostgreSQL, the GNOME desktop and much of Linux use), PHP's `serialize()` format as
JSON, HTML character references, and Markdown as HTML. sc-phplib and sc-pglib convert XML with it.

Reading XML through ranges (`sc::web::document`, `element`, `style`) moved to
[sc-xml](https://github.com/roelofrossouw/simply-cpp-xml) in 4.0.0, as `sc::xml::document`,
`sc::xml::element` and `sc::xml::style`, so drawing and office modules read XML without the web
stack.

**Documentation:** the [simply-cpp wiki](https://github.com/roelofrossouw/simply-cpp/wiki) has a [Web formats guide](https://github.com/roelofrossouw/simply-cpp/wiki/Web) and the [sc-web reference](https://github.com/roelofrossouw/simply-cpp/wiki/Reference-sc-web), plus [getting started](https://github.com/roelofrossouw/simply-cpp/wiki/Getting-Started) for the whole suite.

## Usage

```cmake
find_package(sc-web CONFIG REQUIRED)

target_link_libraries(myapp PRIVATE sc::sc-web-shared)
```

## XML as JSON

`xml_json.h` turns a document into compact JSON text, written straight from libxml2's tree: keys in
a fixed order, numbers as written, so the same document and options always give the same bytes.
sc-phplib's `SC\Xml::toJson()` and sc-pglib's `sc_xml_to_jsonb()` both use it, so a SOAP reply
converted in PHP and a stored one converted in SQL match.

- A SOAP Envelope (1.1 or 1.2) gives its Body's value; any other document is `{"Root": value}`.
- Namespace prefixes go (`a:Name` is `"Name"`), and so do `xmlns` declarations.
- An element with only text is that text, as a string; with nothing (or only white space), or
  `xsi:nil="true"`, it's `null`.
- Otherwise it's an object: `"@name"` for each attribute, then each child element in the order it
  first appears (an array when it's repeated), then `"#text"` for text beside the elements.

```cpp
#include <sc/web/xml_json.h>

sc::web::xml_to_json(R"(<a x="1"><b>2</b><b/><c>04</c></a>)");   // {"a":{"@x":"1","b":["2",null],"c":"04"}}

sc::web::xml_json_options options;
options.root = "VehicleValue";      // start at the first such element, at any depth
options.arrays = {"Item"};          // always arrays, even when there's one
options.types = true;               // true/false and plain numbers (not "04") as JSON's
sc::web::xml_to_json(reply, options);
```

`xml_json_filter` (since 3.3) cleans the JSON while it's written, in the same pass: no second walk
over a tree, so a cleaned reply costs about what a plain one does.

```cpp
sc::web::xml_json_filter filter;
filter.strip_empty = true;                            // no null, "", {} or [] keys; nothing left: null
filter.drop_keys = {"*FieldSpecified", "@type"};      // * and ? patterns on whole keys
filter.drop_values = {"0001-01-01T00:00:00"};         // keys with exactly this text go
filter.null_values = {"-"};                           // this text is null
filter.trim = true;                                   // spaces and line breaks around text go
filter.nested_xml = true;                             // text that is an XML document becomes its JSON
filter.type_keys = {"Mass", "Year"};                  // typed by key: only these...
filter.string_keys = {"*Id"};                         // ...and never these
sc::web::xml_to_json(reply, options, filter);
```

An element whose attributes all go reads as if it had none (`<Mass i:type="x">1500</Mass>` with
`"@type"` dropped is `"1500"`). In arrays only `{}` and `[]` items go: `null` and `""` items keep
their place, and `drop_values` leaves items alone.

`xml_json_shape` (since 3.4) changes the JSON's shape, in the same pass:

```cpp
sc::web::xml_json_shape shape;
shape.root_fallback = true;                           // options.root missing: the whole document
shape.keep_keys = {"Vehicle/Make", "Vehicle/@n"};     // only these (and what holds them)
shape.unwrap = {"Vehicles"};                          // {"Vehicles":{"Vehicle":[...]}} is {"Vehicles":[...]}
shape.rename = {{"VinOrChassis", "vin"}};             // pattern -> key written
shape.attribute_prefix = "_";                         // "@" by default; text_key "#text"
shape.attributes = false;                             // no attributes at all
shape.date_only = true;                               // 2024-05-01T00:00:00 is 2024-05-01
shape.pretty = true;                                  // as PHP's JSON_PRETTY_PRINT
shape.max_bytes = 10'000'000;                         // larger, or nested deeper than max_depth: throws
sc::web::xml_to_json(reply, options, filter, shape);
```

Key patterns take a path too: `"Vehicle/Owner"` is an Owner key inside a Vehicle key at any depth,
`"/R/Id"` starts at the top; `options.root` takes element paths the same way (`"Result/response"`).
Every pattern sees the names as they were, before `rename`.

```cpp
sc::web::xml_to_json_rows(report, "TxInfAndSts", options, filter, shape);  // each such element's JSON
sc::web::is_xml(text);                                                     // well-formed, never throws
sc::web::json_to_xml(R"({"a":{"@x":"1","b":[2.50,null]}})");               // <?xml ...?><a x="1"><b>2.50</b><b/></a>
sc::web::json_to_xml(json, {.soap = true, .ns = "http://tempuri.org/"});   // in a SOAP 1.1 Envelope's Body
```

`json_to_xml` writes what `xml_to_json` reads back: keys elements in order, `"@name"` attributes,
`"#text"` text, arrays repeated elements, null an empty element (or `xsi:nil` with `nil`), numbers as
written.

`xml_json_extra` (since 3.5) adds a few more, and there's one value, a key survey and errors as JSON:

```cpp
sc::web::xml_json_extra extra;
extra.nocase = true;                                  // every pattern and path ignores ASCII case
extra.boolean_values = {{"Y", true}, {"N", false}};   // under boolean_keys, if any; never string_keys
extra.number_format = "za";                           // "R 1 500,00" is 1500.00 ("en": "$1,500.00")
extra.number_keys = {"*Amount"};                      // none: where types are on
extra.sort_keys = true;                               // jsonb's key order: the text hashes as stored jsonb
sc::web::xml_to_json(reply, options, filter, shape, extra);

sc::web::xml_value(reply, "Result/VinOrChassis");     // optional<string>: the first match's text, or "V/@n"
sc::web::xml_json_keys(reply);                        // [{"/R/Id", "string", 1}, ...]: paths, types, counts
sc::web::xml_json_error(e.what());                    // {"error":"..."}, for a batch that keeps why
```

`xml_value` and `xml_to_json_rows` (since 3.5) read the document as a stream: `xml_value` stops at
the match, and rows are converted and freed one by one (1.5 million rows from 163 MB: 640 MB peak,
against 2.1 GB for the whole document as JSON).

Text that isn't well-formed XML throws `sc::web::error` (`<sc/web/error.h>`); nothing is ever fetched. `php_serialize.h`
reads PHP's `serialize()` format the same way, as `json_encode()` would write it:
`sc::web::php_unserialize_json(R"(a:2:{i:0;s:1:"x";i:1;b:1;})")` is `["x",true]`.

## HTML character references

`html_entities.h` encodes and decodes them as Perl's HTML::HTML5::Entities does, so code moving off it
keeps its text: `encode_entities` escapes what isn't a word character, white space or plain ASCII
punctuation (`"` `&` `'` `<` `>`, control characters, symbols such as € or emoji), with HTML 4's
named entity where there is one and a hex one otherwise; `decode_entities` replaces every named
reference of the HTML Standard and decimal and hex ones, with or without `;`.

```cpp
#include <sc/web/html_entities.h>

sc::web::encode_entities("Café <b> & €5");          // Café &lt;b&gt; &amp; &euro;5
sc::web::decode_entities("&lt;p&gt;caf&eacute;&#169");  // <p>café©
```

## Markdown

`markdown.h` turns Markdown into HTML: CommonMark, with GitHub's tables (each column's alignment
kept as `style="text-align: ..."`), strikethrough, task lists and bare links, parsed by
[md4c](https://github.com/mity/md4c). Text is escaped (HTML in the Markdown is text, unless
`raw_html`), fenced code is `<pre><code class="language-x">`, and every heading gets the id GitHub
gives it, so `[see](#12-in-scope)` links reach `## 1.2 In scope`. `headings()` lists them, for a
table of contents.

```cpp
#include <sc/web/markdown.h>

const sc::web::markdown page{"# Report\n\n| Item | Amount |\n|---|--:|\n| Tea | 12.50 |\n"};
page.html();                 // <h1 id="report">Report</h1>\n<table>...<td style="text-align: right">12.50</td>...
page.headings()[0].id;       // "report"
sc::web::markdown::anchor("6.4 Backup layers");   // "64-backup-layers"
```

## Building locally

Run `bash scripts/install.sh` to configure, build, test, package and install.
It needs libxml2 (`libxml2-dev` on Ubuntu, installed if missing; the macOS
SDK has it) and md4c (`libmd4c-dev`, or Homebrew's `md4c`).

```bash
sudo curl -fsSL https://apt.roelof.co.za/setup.sh | bash
sudo apt -y install simply-cpp-web-dev
```
