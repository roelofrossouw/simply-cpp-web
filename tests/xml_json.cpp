// sc::web::xml_to_json: SOAP envelopes, prefixes, text, repeated siblings, attributes, mixed text,
// nil and empty elements, the options, escaping, and what mistakes throw.
#include <sc/web/xml_json.h>

#include "sc_test.h"

#include <string>

namespace {
    std::string json(const std::string &xml, const sc::web::xml_json_options &options = {}) { return sc::web::xml_to_json(xml, options); }
}

int main() {
    const std::string soap = R"(<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/"><s:Header><h>1</h></s:Header>)"
                             R"(<s:Body><R xmlns="http://tempuri.org/"><Res xmlns:a="urn:a" xmlns:i="http://www.w3.org/2001/XMLSchema-instance">)"
                             R"(<a:Id>04012345</a:Id><a:Error i:nil="true"/><a:Empty/><a:Blank>  </a:Blank><a:Ok>true</a:Ok>)"
                             R"(<a:Item>1</a:Item><a:Item>2.50</a:Item><a:Item i:nil="true"/></Res></R></s:Body></s:Envelope>)";

    SECTION("A SOAP 1.1 envelope: the Body's value, prefixes gone, strings, nulls, arrays");
    CHECK_EQ(json(soap), std::string{R"({"R":{"Res":{"Id":"04012345","Error":null,"Empty":null,"Blank":null,"Ok":"true","Item":["1","2.50",null]}}})"});

    SECTION("soap off: the envelope as it is");
    {
        sc::web::xml_json_options o;
        o.soap = false;
        CHECK_EQ(json(R"(<s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope"><s:Body><x>1</x></s:Body></s:Envelope>)", o),
                 std::string{R"({"Envelope":{"Body":{"x":"1"}}})"});
        CHECK_EQ(json(R"(<s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope"><s:Body><x>1</x></s:Body></s:Envelope>)"),
                 std::string{R"({"x":"1"})"});
    }

    SECTION("An Envelope that isn't SOAP's is an ordinary element");
    CHECK_EQ(json(R"(<Envelope><Body>1</Body></Envelope>)"), std::string{R"({"Envelope":{"Body":"1"}})"});

    SECTION("types: booleans and plain numbers, leading zeros and the rest stay strings");
    {
        sc::web::xml_json_options o;
        o.types = true;
        CHECK_EQ(json(soap, o), std::string{R"({"R":{"Res":{"Id":"04012345","Error":null,"Empty":null,"Blank":null,"Ok":true,"Item":[1,2.50,null]}}})"});
        CHECK_EQ(json("<a><b>-0</b><c>-0.0</c><d>-0.5</d><e>1e5</e><f>.5</f><g>1.</g><h>0</h><i>-12</i><j>True</j><k>+1</k></a>", o),
                 std::string{R"({"a":{"b":"-0","c":"-0.0","d":-0.5,"e":"1e5","f":".5","g":"1.","h":0,"i":-12,"j":"True","k":"+1"}})"});
        CHECK_EQ(json(R"(<a n="5" t="false"/>)", o), std::string{R"({"a":{"@n":5,"@t":false}})"});
    }

    SECTION("root: the first element with that local name, at any depth; null when there's none");
    {
        sc::web::xml_json_options o;
        o.root = "Res";
        CHECK_EQ(json(soap, o), std::string{R"({"Id":"04012345","Error":null,"Empty":null,"Blank":null,"Ok":"true","Item":["1","2.50",null]})"});
        o.root = "Item";
        CHECK_EQ(json(soap, o), std::string{R"("1")"});
        o.root = "h"; // in the Header, which soap otherwise drops
        CHECK_EQ(json(soap, o), std::string{R"("1")"});
        o.root = "Missing";
        CHECK_EQ(json(soap, o), std::string{"null"});
        o.root = "a"; // the root itself
        CHECK_EQ(json("<a><b/></a>", o), std::string{R"({"b":null})"});
    }

    SECTION("arrays: named elements are always arrays");
    {
        sc::web::xml_json_options o;
        o.arrays = {"Id", "Item", "Nowhere"};
        CHECK_EQ(json(soap, o), std::string{R"({"R":{"Res":{"Id":["04012345"],"Error":null,"Empty":null,"Blank":null,"Ok":"true","Item":["1","2.50",null]}}})"});
    }

    SECTION("prefixes kept");
    {
        sc::web::xml_json_options o;
        o.prefixes = true;
        CHECK_EQ(json(R"(<p:a xmlns:p="urn:p" xmlns:q="urn:q" p:x="1"><q:b>1</q:b><p:b>2</p:b><q:b>3</q:b></p:a>)", o),
                 std::string{R"({"p:a":{"@p:x":"1","q:b":["1","3"],"p:b":"2"}})"});
        o.prefixes = false;
        CHECK_EQ(json(R"(<p:a xmlns:p="urn:p" xmlns:q="urn:q" p:x="1"><q:b>1</q:b><p:b>2</p:b><q:b>3</q:b></p:a>)", o),
                 std::string{R"({"a":{"@x":"1","b":["1","2","3"]}})"});
    }

    SECTION("An undeclared prefix goes as well");
    CHECK_EQ(json(R"(<typ:a><typ:b>1</typ:b></typ:a>)"), std::string{R"({"a":{"b":"1"}})"});

    SECTION("Attributes, mixed text, order of first appearance");
    CHECK_EQ(json(R"(<a id="7" xmlns:x="urn:x" x:k="v">hello <b>1</b><c/><b>2</b> world<![CDATA[ & more]]></a>)"),
             std::string{R"({"a":{"@id":"7","@k":"v","b":["1","2"],"c":null,"#text":"hello  world & more"}})"});
    CHECK_EQ(json(R"(<a unit="mm">12</a>)"), std::string{R"({"a":{"@unit":"mm","#text":"12"}})"});
    CHECK_EQ(json(R"(<a unit="mm"/>)"), std::string{R"({"a":{"@unit":"mm"}})"});
    CHECK_EQ(json(R"(<a xmlns:i="http://www.w3.org/2001/XMLSchema-instance" i:nil="false" i:type="T">x</a>)"),
             std::string{R"({"a":{"@type":"T","#text":"x"}})"});
    CHECK_EQ(json(R"(<a xmlns:i="http://www.w3.org/2001/XMLSchema-instance" i:nil="1" k="v"><b/></a>)"), std::string{R"({"a":null})"});

    SECTION("Escaping: quotes, backslashes, control characters; UTF-8 and / as they are");
    CHECK_EQ(json("<a>q\"b\\s/ \t\r\n&#xD;é☺</a>", {}), std::string{"{\"a\":\"q\\\"b\\\\s/ \\t\\n\\ré☺\"}"}); // \r\n read as \n, as XML does
    CHECK_EQ(json("<a>&lt;&amp;&gt;</a>"), std::string{R"({"a":"<&>"})"});

    SECTION("Text keeps its white space; only all-blank text is empty");
    CHECK_EQ(json("<a> x </a>"), std::string{R"({"a":" x "})"});
    CHECK_EQ(json("<a>\n  <b>1</b>\n</a>"), std::string{R"({"a":{"b":"1"}})"});

    SECTION("A byte order mark and a declaration; another encoding");
    CHECK_EQ(json("\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?><a>1</a>"), std::string{R"({"a":"1"})"});
    CHECK_EQ(json("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><a>\xE9</a>"), std::string{"{\"a\":\"\xC3\xA9\"}"});
    {
        sc::web::xml_json_options o;
        o.encoding = "UTF-8"; // the text is UTF-8, whatever it declares (as a database's is)
        CHECK_EQ(json("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><a>\xC3\xA9</a>", o), std::string{"{\"a\":\"\xC3\xA9\"}"});
        CHECK_EQ(json("\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?><a>1</a>", o), std::string{R"({"a":"1"})"}); // its byte order mark too
        o.encoding = "utf8";
        CHECK_EQ(json("\xEF\xBB\xBF<a>1</a>", o), std::string{R"({"a":"1"})"});
    }

    SECTION("Mistakes throw sc::web::error");
    CHECK_THROWS_AS(json("<a><b></a>"), sc::web::error);
    CHECK_THROWS_AS(json(""), sc::web::error);
    CHECK_THROWS_AS(json("not xml"), sc::web::error);
    CHECK_THROWS_AS(json("<a/><b/>"), sc::web::error);

    SECTION("External entities are never read");
    CHECK_EQ(json(R"(<!DOCTYPE a [<!ENTITY x SYSTEM "file:///etc/passwd">]><a>[&x;]</a>)"), std::string{R"({"a":"[]"})"});
    CHECK_EQ(json(R"(<!DOCTYPE a [<!ENTITY x "inner">]><a>[&x;]</a>)"), std::string{R"({"a":"[inner]"})"});

    TEST_SUMMARY();
}
