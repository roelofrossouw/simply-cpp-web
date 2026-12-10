// sc::web::xml_to_json: SOAP envelopes, prefixes, text, repeated siblings, attributes, mixed text,
// nil and empty elements, the options, escaping, and what mistakes throw.
#include <sc/web/xml_json.h>

#include "sc_test.h"

#include <string>

namespace {
    std::string json(const std::string &xml, const sc::web::xml_json_options &options = {}) { return sc::web::xml_to_json(xml, options); }
    std::string filtered(const std::string &xml, const sc::web::xml_json_filter &filter, const sc::web::xml_json_options &options = {}) {
        return sc::web::xml_to_json(xml, options, filter);
    }
    std::string shaped(const std::string &xml, const sc::web::xml_json_shape &shape, const sc::web::xml_json_options &options = {},
                       const sc::web::xml_json_filter &filter = {}) {
        return sc::web::xml_to_json(xml, options, filter, shape);
    }
    std::string rows(const std::string &xml, const std::string &element, const sc::web::xml_json_options &options = {},
                     const sc::web::xml_json_filter &filter = {}, const sc::web::xml_json_shape &shape = {}) {
        std::string all;
        for (const auto &row: sc::web::xml_to_json_rows(xml, element, options, filter, shape)) all += row + "\n";
        return all;
    }
    std::string xml_of(const std::string &json, sc::web::json_xml_options options = {}) {
        options.declaration = false;
        return sc::web::json_to_xml(json, options);
    }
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

    // Synthetic documents shaped like the replies the converter is for (no real data)
    SECTION("An ISO 20022 pain.002 status report: default namespace, repeated blocks, Ccy attributes");
    {
        const std::string pain = R"(<?xml version="1.0" encoding="UTF-8"?>)"
                                 R"(<Document xmlns="urn:iso:std:iso:20022:tech:xsd:pain.002.001.03" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">)"
                                 R"(<CstmrPmtStsRpt><GrpHdr><MsgId>STS-0001</MsgId><CreDtTm>2026-01-02T03:04:05</CreDtTm></GrpHdr>)"
                                 R"(<OrgnlGrpInfAndSts><OrgnlMsgId>BATCH-01</OrgnlMsgId><OrgnlNbOfTxs>3</OrgnlNbOfTxs><GrpSts>PART</GrpSts></OrgnlGrpInfAndSts>)"
                                 R"(<OrgnlPmtInfAndSts><OrgnlPmtInfId>PMT-1</OrgnlPmtInfId>)"
                                 R"(<TxInfAndSts><OrgnlEndToEndId>E2E-1</OrgnlEndToEndId><TxSts>ACCP</TxSts>)"
                                 R"(<OrgnlTxRef><Amt><InstdAmt Ccy="ZAR">100.00</InstdAmt></Amt></OrgnlTxRef></TxInfAndSts>)"
                                 R"(<TxInfAndSts><OrgnlEndToEndId>E2E-2</OrgnlEndToEndId><TxSts>RJCT</TxSts>)"
                                 R"(<StsRsnInf><Rsn><Cd>AC01</Cd></Rsn><AddtlInf>Account 0012 closed</AddtlInf></StsRsnInf>)"
                                 R"(<OrgnlTxRef><Amt><InstdAmt Ccy="ZAR">25.50</InstdAmt></Amt></OrgnlTxRef></TxInfAndSts></OrgnlPmtInfAndSts>)"
                                 R"(<OrgnlPmtInfAndSts><OrgnlPmtInfId>PMT-2</OrgnlPmtInfId>)"
                                 R"(<TxInfAndSts><OrgnlEndToEndId>E2E-3</OrgnlEndToEndId><TxSts>ACCP</TxSts></TxInfAndSts></OrgnlPmtInfAndSts>)"
                                 R"(</CstmrPmtStsRpt></Document>)";
        const std::string pmt1 = R"({"OrgnlPmtInfId":"PMT-1","TxInfAndSts":[{"OrgnlEndToEndId":"E2E-1","TxSts":"ACCP","OrgnlTxRef":{"Amt":{"InstdAmt":{"@Ccy":"ZAR","#text":"100.00"}}}},)"
                                 R"({"OrgnlEndToEndId":"E2E-2","TxSts":"RJCT","StsRsnInf":{"Rsn":{"Cd":"AC01"},"AddtlInf":"Account 0012 closed"},"OrgnlTxRef":{"Amt":{"InstdAmt":{"@Ccy":"ZAR","#text":"25.50"}}}}]})";
        const std::string head = R"({"Document":{"CstmrPmtStsRpt":{"GrpHdr":{"MsgId":"STS-0001","CreDtTm":"2026-01-02T03:04:05"},)"
                                 R"("OrgnlGrpInfAndSts":{"OrgnlMsgId":"BATCH-01","OrgnlNbOfTxs":"3","GrpSts":"PART"},"OrgnlPmtInfAndSts":[)";
        // A single TxInfAndSts is an object by default ...
        CHECK_EQ(json(pain), head + pmt1 + R"(,{"OrgnlPmtInfId":"PMT-2","TxInfAndSts":{"OrgnlEndToEndId":"E2E-3","TxSts":"ACCP"}}]}}})");
        // ... and an array when named, so every block reads the same way
        sc::web::xml_json_options o;
        o.arrays = {"OrgnlPmtInfAndSts", "TxInfAndSts"};
        CHECK_EQ(json(pain, o), head + pmt1 + R"(,{"OrgnlPmtInfId":"PMT-2","TxInfAndSts":[{"OrgnlEndToEndId":"E2E-3","TxSts":"ACCP"}]}]}}})");
        o.root = "OrgnlGrpInfAndSts";
        o.types = true;
        CHECK_EQ(json(pain, o), std::string{R"({"OrgnlMsgId":"BATCH-01","OrgnlNbOfTxs":3,"GrpSts":"PART"})"}); // root: the element's own value
    }

    SECTION("A DMARC aggregate report: records and DKIM results as arrays when named");
    {
        const std::string dmarc = R"(<?xml version="1.0"?><feedback><report_metadata><org_name>example.net</org_name><report_id>r-1</report_id>)"
                                  R"(<date_range><begin>1700000000</begin><end>1700086399</end></date_range></report_metadata>)"
                                  R"(<policy_published><domain>example.com</domain><p>none</p></policy_published>)"
                                  R"(<record><row><source_ip>192.0.2.10</source_ip><count>2</count></row>)"
                                  R"(<auth_results><dkim><domain>example.com</domain><result>pass</result></dkim><spf><domain>example.com</domain><result>pass</result></spf></auth_results></record>)"
                                  R"(</feedback>)";
        sc::web::xml_json_options o;
        o.arrays = {"record", "dkim"};
        o.types = true;
        CHECK_EQ(json(dmarc, o), std::string{R"({"feedback":{"report_metadata":{"org_name":"example.net","report_id":"r-1","date_range":{"begin":1700000000,"end":1700086399}},)"
                                             R"("policy_published":{"domain":"example.com","p":"none"},"record":[{"row":{"source_ip":"192.0.2.10","count":2},)"
                                             R"("auth_results":{"dkim":[{"domain":"example.com","result":"pass"}],"spf":{"domain":"example.com","result":"pass"}}}]}})"});
    }

    SECTION("filter: none set is the same as no filter");
    CHECK_EQ(filtered(soap, {}), json(soap));

    SECTION("strip_empty: null, \"\", {} and [] keys go, and what becomes empty with them");
    {
        sc::web::xml_json_filter f;
        f.strip_empty = true;
        CHECK_EQ(filtered(soap, f), std::string{R"({"R":{"Res":{"Id":"04012345","Ok":"true","Item":["1","2.50",null]}}})"});
        CHECK_EQ(filtered(R"(<a><b><c/><d x=""/></b><e>1</e></a>)", f), std::string{R"({"a":{"e":"1"}})"});
        CHECK_EQ(filtered(R"(<a><b><c/></b><b><c>1</c></b><b/></a>)", f), std::string{R"({"a":{"b":[{"c":"1"},null]}})"}); // {} items go, null stays
        CHECK_EQ(filtered(R"(<a><b><c/></b><b><c/></b></a>)", f), std::string{"null"}); // nothing left
        CHECK_EQ(filtered(R"(<a x="">  </a>)", f), std::string{"null"});
        sc::web::xml_json_options o;
        o.root = "Res";
        CHECK_EQ(filtered(R"(<a><Res><b/></Res></a>)", f, o), std::string{"null"});
    }

    SECTION("drop_keys: patterns on whole keys, attributes with their @");
    {
        sc::web::xml_json_filter f;
        f.drop_keys = {"*FieldSpecified", "@type", "#text", "Id?"};
        CHECK_EQ(filtered(R"(<a xmlns:i="http://www.w3.org/2001/XMLSchema-instance"><MassFieldSpecified>true</MassFieldSpecified>)"
                          R"(<Mass i:type="x">1500</Mass><m t="1">txt<n/></m><Id>1</Id><Id2>2</Id2><Id23>3</Id23></a>)", f),
                 std::string{R"({"a":{"Mass":"1500","m":{"@t":"1","n":null},"Id":"1","Id23":"3"}})"}); // Mass: no attribute left, so its text
        f.drop_keys = {"a"};
        CHECK_EQ(filtered("<a>1</a>", f), std::string{"{}"});
        f.drop_keys = {"*"};
        CHECK_EQ(filtered(R"(<a x="1"><b/></a>)", f), std::string{"{}"});
        f.drop_keys = {"b*"};
        CHECK_EQ(filtered(R"(<a><b>1</b><b>2</b>text</a>)", f), std::string{R"({"a":"text"})"}); // only text is left
        f.drop_keys = {"Pre:*"};
        sc::web::xml_json_options o;
        o.prefixes = true;
        CHECK_EQ(filtered(R"(<a xmlns:Pre="urn:p"><Pre:b>1</Pre:b><c>2</c></a>)", f, o), std::string{R"({"a":{"c":"2"}})"});
    }

    SECTION("drop_values: keys with exactly that text go; array items stay");
    {
        sc::web::xml_json_filter f;
        f.drop_values = {"0001-01-01T00:00:00", "N/A"};
        CHECK_EQ(filtered(R"(<a d="N/A" e="n/a"><b>0001-01-01T00:00:00</b><c>0001-01-01T00:00:00Z</c><i>N/A</i><i>1</i><m x="1">N/A</m></a>)", f),
                 std::string{R"({"a":{"@e":"n/a","c":"0001-01-01T00:00:00Z","i":["N/A","1"],"m":{"@x":"1"}}})"});
        CHECK_EQ(filtered("<a>N/A</a>", f), std::string{"{}"});
        f.strip_empty = true;
        CHECK_EQ(filtered("<a><b>N/A</b></a>", f), std::string{"null"});
    }

    SECTION("null_values: that text is null, in arrays too; strip_empty then drops the keys");
    {
        sc::web::xml_json_filter f;
        f.null_values = {"-", ""};
        CHECK_EQ(filtered(R"(<a x="" y="-"><b>-</b><i>-</i><i>2</i></a>)", f), std::string{R"({"a":{"@x":null,"@y":null,"b":null,"i":[null,"2"]}})"});
        f.strip_empty = true;
        CHECK_EQ(filtered(R"(<a x="" y="-" z="1"><b>-</b><i>-</i><i>2</i></a>)", f), std::string{R"({"a":{"@z":"1","i":[null,"2"]}})"});
    }

    SECTION("trim: around text and attribute values; the comparisons see the trimmed text");
    {
        sc::web::xml_json_filter f;
        f.trim = true;
        CHECK_EQ(filtered("<a x=\" 1 \"><b>  ABC\n </b><c> x y </c><m q=\"1\"> t </m></a>", f), std::string{R"({"a":{"@x":"1","b":"ABC","c":"x y","m":{"@q":"1","#text":"t"}}})"});
        f.drop_values = {"ABC"};
        f.strip_empty = true;
        CHECK_EQ(filtered(R"(<a x="  "><b> ABC </b><c>1</c></a>)", f), std::string{R"({"a":{"c":"1"}})"});
        f = {};
        CHECK_EQ(filtered(R"(<a> ABC </a>)", f), std::string{R"({"a":" ABC "})"});
    }

    SECTION("nested_xml: escaped documents become JSON; other text stays text");
    {
        sc::web::xml_json_filter f;
        f.nested_xml = true;
        CHECK_EQ(filtered(R"(<a><r>&lt;?xml version="1.0" encoding="utf-16"?&gt;&lt;v&gt;&lt;p&gt;1&lt;/p&gt;&lt;/v&gt;</r><t>&lt;not xml</t><u>&lt;b&gt;x&lt;/b&gt; y</u><w>1 &lt; 2</w></a>)", f),
                 std::string{R"({"a":{"r":{"v":{"p":"1"}},"t":"<not xml","u":"<b>x</b> y","w":"1 < 2"}})"});
        CHECK_EQ(filtered(R"(<a x="&lt;b/&gt;"><r><![CDATA[ <s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/"><s:Body><R><i>1</i></R></s:Body></s:Envelope>]]></r></a>)", f),
                 std::string{R"({"a":{"@x":"<b/>","r":{"R":{"i":"1"}}}})"}); // attributes stay text; SOAP inside unwrapped
        // The same options and filter inside; root only for the outer document
        f.strip_empty = true;
        sc::web::xml_json_options o;
        o.types = true;
        o.arrays = {"i"};
        o.root = "r";
        CHECK_EQ(filtered(R"(<a><r>&lt;v&gt;&lt;i&gt;1&lt;/i&gt;&lt;e/&gt;&lt;r&gt;2&lt;/r&gt;&lt;/v&gt;</r></a>)", f, o), std::string{R"({"v":{"i":[1],"r":2}})"});
        CHECK_EQ(filtered(R"(<a><r>&lt;v&gt;&lt;e/&gt;&lt;/v&gt;</r><s>1</s></a>)", f), std::string{R"({"a":{"s":"1"}})"});
        // Four levels at most: the fifth stays text
        std::string inner = "<z>1</z>";
        for (int level = 0; level < 5; ++level) {
            std::string escaped;
            for (const char c: inner) {
                if (c == '<') escaped += "&lt;";
                else if (c == '&') escaped += "&amp;";
                else escaped += c;
            }
            inner = "<n" + std::to_string(level) + ">" + escaped + "</n" + std::to_string(level) + ">";
        }
        f = {};
        f.nested_xml = true;
        CHECK_EQ(filtered(inner, f), std::string{R"({"n4":{"n3":{"n2":{"n1":{"n0":"<z>1</z>"}}}}})"});
    }

    SECTION("type_keys and string_keys: typing by key");
    {
        sc::web::xml_json_filter f;
        f.type_keys = {"Mass", "Year", "@n*", "Flag"};
        const std::string doc = R"(<a n="5" m="6"><Mass u="kg">1500</Mass><Year>2020</Year><Id>0401</Id><Count>3</Count><Flag>true</Flag><Year>x</Year></a>)";
        CHECK_EQ(filtered(doc, f), std::string{R"({"a":{"@n":5,"@m":"6","Mass":{"@u":"kg","#text":1500},"Year":[2020,"x"],"Id":"0401","Count":"3","Flag":true}})"});
        f.type_keys.clear();
        f.string_keys = {"Id", "@*"};
        sc::web::xml_json_options o;
        o.types = true;
        CHECK_EQ(filtered(doc, f, o), std::string{R"({"a":{"@n":"5","@m":"6","Mass":{"@u":"kg","#text":1500},"Year":[2020,"x"],"Id":"0401","Count":3,"Flag":true}})"});
        f.type_keys = {"Count", "Id"}; // string_keys win
        CHECK_EQ(filtered(doc, f), std::string{R"({"a":{"@n":"5","@m":"6","Mass":{"@u":"kg","#text":"1500"},"Year":["2020","x"],"Id":"0401","Count":3,"Flag":"true"}})"});
    }

    SECTION("A cleaned reply, as 1web's reply_clean() has it");
    {
        sc::web::xml_json_filter f;
        f.strip_empty = true;
        f.drop_keys = {"*FieldSpecified", "@xmlns*", "@type"};
        f.drop_values = {"0001-01-01T00:00:00"};
        CHECK_EQ(filtered(R"(<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/"><s:Body><R xmlns:i="http://www.w3.org/2001/XMLSchema-instance">)"
                          R"(<Date>0001-01-01T00:00:00</Date><DateFieldSpecified>false</DateFieldSpecified><Make i:type="t">X</Make><Opt i:nil="true"/>)"
                          R"(<List/><Items><Item><Code/></Item><Item><Code>A</Code></Item></Items></R></s:Body></s:Envelope>)", f),
                 std::string{R"({"R":{"Make":"X","Items":{"Item":[{"Code":"A"}]}}})"});
    }

    SECTION("root as a path: parents' names, any depth or from the top; * and ?");
    {
        const std::string doc = R"(<a><x><id>1</id></x><y><id>2</id><z><id>3</id></z></y></a>)";
        sc::web::xml_json_options o;
        o.root = "y/id";
        CHECK_EQ(json(doc, o), std::string{R"("2")"});
        o.root = "z/id";
        CHECK_EQ(json(doc, o), std::string{R"("3")"});
        o.root = "/a/y/id";
        CHECK_EQ(json(doc, o), std::string{R"("2")"});
        o.root = "/y/id"; // y isn't the document's root element
        CHECK_EQ(json(doc, o), std::string{"null"});
        o.root = "?/id";
        CHECK_EQ(json(doc, o), std::string{R"("1")"});
    }

    SECTION("root_fallback: the whole document when root isn't there");
    {
        sc::web::xml_json_options o;
        o.root = "Missing";
        sc::web::xml_json_shape sh;
        sh.root_fallback = true;
        CHECK_EQ(shaped(soap, sh, o), json(soap));
        o.root = "Res";
        CHECK_EQ(shaped(soap, sh, o), json(soap, o));
    }

    SECTION("Key patterns with paths: arrays, drop_keys, types by where a key is");
    {
        const std::string doc = R"(<a><v><o>1</o><id>01</id></v><w><o>2</o><id>02</id></w><o>3</o></a>)";
        sc::web::xml_json_options o;
        o.arrays = {"v/o"};
        CHECK_EQ(json(doc, o), std::string{R"({"a":{"v":{"o":["1"],"id":"01"},"w":{"o":"2","id":"02"},"o":"3"}})"});
        o.arrays = {"/a/o"};
        CHECK_EQ(json(doc, o), std::string{R"({"a":{"v":{"o":"1","id":"01"},"w":{"o":"2","id":"02"},"o":["3"]}})"});
        sc::web::xml_json_filter f;
        f.drop_keys = {"w/*", "a/o"};
        CHECK_EQ(filtered(doc, f), std::string{R"({"a":{"v":{"o":"1","id":"01"},"w":null}})"}); // w's content gone, so w is null
        f = {};
        f.type_keys = {"v/*"};
        CHECK_EQ(filtered(doc, f), std::string{R"({"a":{"v":{"o":1,"id":"01"},"w":{"o":"2","id":"02"},"o":"3"}})"});
        f.type_keys = {"o"};
        f.string_keys = {"/a/o"};
        CHECK_EQ(filtered(doc, f), std::string{R"({"a":{"v":{"o":1,"id":"01"},"w":{"o":2,"id":"02"},"o":"3"}})"});
        f = {};
        f.drop_keys = {"v/@k", "w/#text"};
        CHECK_EQ(filtered(R"(<a><v k="1" j="2"/><w k="1">t<x/></w></a>)", f), std::string{R"({"a":{"v":{"@j":"2"},"w":{"@k":"1","x":null}}})"});
    }

    SECTION("keep_keys: what matches, with the objects and arrays on the way to it");
    {
        const std::string doc = R"(<r><v n="1"><make>A</make><vin>X1</vin><o><name>P</name><id>7</id></o></v><v n="2"><make>B</make><vin>X2</vin></v><t>9</t></r>)";
        sc::web::xml_json_shape sh;
        sh.keep_keys = {"make", "o"};
        CHECK_EQ(shaped(doc, sh), std::string{R"({"r":{"v":[{"make":"A","o":{"name":"P","id":"7"}},{"make":"B"}]}})"});
        sh.keep_keys = {"v/@n", "/r/t"};
        CHECK_EQ(shaped(doc, sh), std::string{R"({"r":{"v":[{"@n":"1"},{"@n":"2"}],"t":"9"}})"});
        sh.keep_keys = {"nothing"};
        CHECK_EQ(shaped(doc, sh), std::string{"{}"});
        sc::web::xml_json_filter f;
        f.strip_empty = true;
        CHECK_EQ(shaped(doc, sh, {}, f), std::string{"null"});
        sh.keep_keys = {"r"}; // the root: everything
        CHECK_EQ(shaped(doc, sh), json(doc));
        sh.keep_keys = {"#text"};
        CHECK_EQ(shaped(R"(<a><b x="1">t<c/></b></a>)", sh), std::string{R"({"a":{"b":{"#text":"t"}}})"});
    }

    SECTION("unwrap: a wrapper of one kind of element is their array");
    {
        sc::web::xml_json_shape sh;
        sh.unwrap = {"Vehicles", "Items"};
        CHECK_EQ(shaped(R"(<r><Vehicles><Vehicle><id>1</id></Vehicle><Vehicle><id>2</id></Vehicle></Vehicles><Items><Item>a</Item></Items>)"
                        R"(<Other><Vehicle>1</Vehicle></Other></r>)", sh),
                 std::string{R"({"r":{"Vehicles":[{"id":"1"},{"id":"2"}],"Items":["a"],"Other":{"Vehicle":"1"}}})"});
        // Attributes, text, or two kinds of element: left as they are
        CHECK_EQ(shaped(R"(<r><Items n="1"><Item>a</Item></Items></r>)", sh), std::string{R"({"r":{"Items":{"@n":"1","Item":"a"}}})"});
        CHECK_EQ(shaped(R"(<r><Items><Item>a</Item><Count>1</Count></Items></r>)", sh), std::string{R"({"r":{"Items":{"Item":"a","Count":"1"}}})"});
        CHECK_EQ(shaped(R"(<r><Items/></r>)", sh), std::string{R"({"r":{"Items":null}})"});
        // Patterns inside still see the element names
        sc::web::xml_json_filter f;
        f.drop_keys = {"Item/x"};
        CHECK_EQ(shaped(R"(<r><Items><Item><x>1</x><y>2</y></Item></Items></r>)", sh, {}, f), std::string{R"({"r":{"Items":[{"y":"2"}]}})"});
        // A repeated wrapper: each unwrapped
        CHECK_EQ(shaped(R"(<r><Items><Item>a</Item></Items><Items><Item>b</Item><Item>c</Item></Items></r>)", sh), std::string{R"({"r":{"Items":[["a"],["b","c"]]}})"});
    }

    SECTION("rename: the first pattern that matches; other patterns see the old names");
    {
        sc::web::xml_json_shape sh;
        sh.rename = {{"VinOrChassis", "vin"}, {"@type", "kind"}, {"v/#text", "value"}, {"/r", "root"}};
        sc::web::xml_json_filter f;
        f.type_keys = {"VinOrChassis"};
        CHECK_EQ(shaped(R"(<r><VinOrChassis>123</VinOrChassis><v type="t">x<y/></v></r>)", sh, {}, f), std::string{R"({"root":{"vin":123,"v":{"kind":"t","y":null,"value":"x"}}})"});
    }

    SECTION("attribute_prefix, text_key, attributes off");
    {
        sc::web::xml_json_shape sh;
        sh.attribute_prefix = "_";
        sh.text_key = "value";
        CHECK_EQ(shaped(R"(<a x="1">t<b/></a>)", sh), std::string{R"({"a":{"_x":"1","b":null,"value":"t"}})"});
        sh.attribute_prefix = "";
        CHECK_EQ(shaped(R"(<a x="1"/>)", sh), std::string{R"({"a":{"x":"1"}})"});
        sc::web::xml_json_filter f;
        f.drop_keys = {"_x"};
        sh.attribute_prefix = "_";
        CHECK_EQ(shaped(R"(<a x="1" y="2"/>)", sh, {}, f), std::string{R"({"a":{"_y":"2"}})"});
        sh = {};
        sh.attributes = false;
        CHECK_EQ(shaped(R"(<a x="1"><b y="2">3</b><c z="1"/></a>)", sh), std::string{R"({"a":{"b":"3","c":null}})"});
    }

    SECTION("date_only: midnight is the date; other times stay");
    {
        sc::web::xml_json_shape sh;
        sh.date_only = true;
        CHECK_EQ(shaped(R"(<a d="2024-05-01T00:00:00"><b>2024-05-01T00:00:00</b><c>2024-05-01T00:00:00.000</c><d>2024-05-01T00:00:00+02:00</d>)"
                        R"(<e>2024-05-01T00:00:00Z</e><f>2024-05-01T00:00:01</f><g>2024-05-01T00:00:00.</g><h>2024-05-01T00:00:00+2</h></a>)", sh),
                 std::string{R"({"a":{"@d":"2024-05-01","b":"2024-05-01","c":"2024-05-01","d":"2024-05-01","e":"2024-05-01","f":"2024-05-01T00:00:01",)"
                             R"("g":"2024-05-01T00:00:00.","h":"2024-05-01T00:00:00+2"}})"});
        sc::web::xml_json_filter f; // drop_values sees the text as it was
        f.drop_values = {"0001-01-01T00:00:00"};
        CHECK_EQ(shaped("<a><b>0001-01-01T00:00:00</b><c>0001-01-01T00:00:00Z</c></a>", sh, {}, f), std::string{R"({"a":{"c":"0001-01-01"}})"});
    }

    SECTION("pretty: as PHP's JSON_PRETTY_PRINT");
    {
        sc::web::xml_json_shape sh;
        sh.pretty = true;
        CHECK_EQ(shaped(R"(<a x="1"><b>2</b><b/><c>a,b:{"}</c><e><f/></e></a>)", sh),
                 std::string{"{\n    \"a\": {\n        \"@x\": \"1\",\n        \"b\": [\n            \"2\",\n            null\n        ],\n        \"c\": \"a,b:{\\\"}\",\n"
                             "        \"e\": {\n            \"f\": null\n        }\n    }\n}"});
        sc::web::xml_json_filter f;
        f.strip_empty = true;
        CHECK_EQ(shaped("<a><b/></a>", sh, {}, f), std::string{"null"});
        sh.keep_keys = {"x"};
        CHECK_EQ(shaped("<a><b/></a>", sh), std::string{"{}"});
    }

    SECTION("max_bytes and max_depth throw");
    {
        sc::web::xml_json_shape sh;
        sh.max_bytes = 10;
        CHECK_EQ(shaped("<a>1</a>", sh), std::string{R"({"a":"1"})"});
        CHECK_THROWS_AS(shaped("<a>12345</a>", sh), sc::web::error);
        sh = {};
        sh.max_depth = 2;
        CHECK_EQ(shaped("<a><b>1</b></a>", sh), std::string{R"({"a":{"b":"1"}})"});
        CHECK_THROWS_AS(shaped("<a><b><c/></b></a>", sh), sc::web::error);
    }

    SECTION("rows: each element named, its value with the options");
    {
        const std::string report = R"(<Doc xmlns="urn:iso"><Rpt><Tx><Id>1</Id><Sts>ACCP</Sts></Tx><Tx><Id>2</Id><Sts/></Tx></Rpt><Other><Tx><Id>3</Id></Tx></Other></Doc>)";
        CHECK_EQ(rows(report, "Tx"), std::string{"{\"Id\":\"1\",\"Sts\":\"ACCP\"}\n{\"Id\":\"2\",\"Sts\":null}\n{\"Id\":\"3\"}\n"});
        CHECK_EQ(rows(report, "Rpt/Tx"), std::string{"{\"Id\":\"1\",\"Sts\":\"ACCP\"}\n{\"Id\":\"2\",\"Sts\":null}\n"});
        sc::web::xml_json_options o;
        o.types = true;
        o.root = "ignored";
        sc::web::xml_json_filter f;
        f.strip_empty = true;
        CHECK_EQ(rows(report, "Tx", o, f), std::string{"{\"Id\":1,\"Sts\":\"ACCP\"}\n{\"Id\":2}\n{\"Id\":3}\n"});
        f.drop_keys = {"Id"};
        CHECK_EQ(rows(report, "Tx", o, f), std::string{"{\"Sts\":\"ACCP\"}\n"}); // empty rows left out
        CHECK_EQ(rows(report, "Missing"), std::string{});
        CHECK_EQ(rows("<a><a><a/></a></a>", "a"), std::string{"{\"a\":{\"a\":null}}\n"}); // never inside one found
        CHECK_THROWS_AS(rows(report, ""), sc::web::error);
        CHECK_THROWS_AS(rows("<a>", "a"), sc::web::error);
    }

    SECTION("is_xml");
    CHECK(sc::web::is_xml("<a/>"));
    CHECK(sc::web::is_xml(soap));
    CHECK(!sc::web::is_xml(""));
    CHECK(!sc::web::is_xml("error code: 522"));
    CHECK(!sc::web::is_xml("<html><body><p>bad<br></body></html>"));
    CHECK(!sc::web::is_xml("<a/><b/>"));

    SECTION("json_to_xml: elements, attributes, text, arrays, nulls, numbers as written");
    CHECK_EQ(xml_of(R"({"a":{"@x":"1","b":["2",null],"c":2.50,"d":true,"e":{"#text":"t","@y":"&<\""},"f":"a&b<c>"}})"),
             std::string{R"(<a x="1"><b>2</b><b/><c>2.50</c><d>true</d><e y="&amp;&lt;&quot;">t</e><f>a&amp;b&lt;c&gt;</f></a>)"});
    CHECK_EQ(sc::web::json_to_xml(R"({"a":1})"), std::string{R"(<?xml version="1.0" encoding="UTF-8"?><a>1</a>)"});
    CHECK_EQ(xml_of(R"({"a":{"b":1,"#text":"x","c":2}})"), std::string{"<a><b>1</b>x<c>2</c></a>"});
    CHECK_EQ(xml_of(R"({"a":{"@x":null,"b":{}}})"), std::string{"<a><b/></a>"});
    CHECK_EQ(xml_of(R"({"a":""})"), std::string{"<a/>"});
    CHECK_EQ(xml_of(R"({"a":"line\nnext\ttab"})"), std::string{"<a>line\nnext\ttab</a>"});
    CHECK_EQ(xml_of(R"({"a":{"@v":"line\nnext"}})"), std::string{"<a v=\"line&#10;next\"/>"});
    CHECK_EQ(xml_of(R"({"a":12345678901234567890,"b":-3})", {.root = "r"}), std::string{"<r><a>12345678901234567890</a><b>-3</b></r>"});
    {
        sc::web::json_xml_options o;
        o.nil = true;
        CHECK_EQ(xml_of(R"({"a":{"b":null}})", o), std::string{R"(<a><b xmlns:i="http://www.w3.org/2001/XMLSchema-instance" i:nil="true"/></a>)"});
        o = {};
        o.soap = true;
        o.ns = "http://tempuri.org/";
        CHECK_EQ(xml_of(R"({"GetInfo":{"Id":"04"},"Other":1})", o),
                 std::string{R"(<soap:Envelope xmlns:soap="http://schemas.xmlsoap.org/soap/envelope/"><soap:Body><GetInfo xmlns="http://tempuri.org/"><Id>04</Id></GetInfo>)"
                             R"(<Other xmlns="http://tempuri.org/">1</Other></soap:Body></soap:Envelope>)"});
        o = {};
        o.pretty = true;
        o.attribute_prefix = "_";
        o.text_key = "value";
        CHECK_EQ(xml_of(R"({"a":{"_x":"1","b":{"c":["1","2"]},"m":{"value":"t","i":"1"}}})", o),
                 std::string{"<a x=\"1\">\n  <b>\n    <c>1</c>\n    <c>2</c>\n  </b>\n  <m>t<i>1</i></m>\n</a>"});
        o = {};
        o.root = "list";
        CHECK_EQ(xml_of(R"(["1","2"])", o), std::string{"<list>1</list><list>2</list>"});
    }
    CHECK_THROWS_AS(xml_of("not json"), sc::web::error);
    CHECK_THROWS_AS(xml_of(R"({"a":1,"b":2})"), sc::web::error);       // two roots
    CHECK_THROWS_AS(xml_of(R"({"a":[[1]]})"), sc::web::error);          // an array in an array
    CHECK_THROWS_AS(xml_of(R"({"1a":1})"), sc::web::error);             // not a name
    CHECK_THROWS_AS(xml_of(R"({"a":{"@x":{"y":1}}})"), sc::web::error); // an attribute that isn't text
    CHECK_THROWS_AS(xml_of(R"({"a":"\u0001"})"), sc::web::error);       // no such character in XML 1.0

    SECTION("json_to_xml and xml_to_json: round trips");
    {
        const std::string doc = R"(<a x="1"><b>2</b><b/><c><d>t</d></c><m y="2">text</m></a>)";
        CHECK_EQ(xml_of(json(doc)), doc);
        CHECK_EQ(json(xml_of(json(soap))), json(soap));
    }

    SECTION("extra.nocase: patterns, root, rows and value paths ignore ASCII case");
    {
        sc::web::xml_json_options o;
        sc::web::xml_json_filter f;
        sc::web::xml_json_shape sh;
        sc::web::xml_json_extra x;
        x.nocase = true;
        f.drop_keys = {"secret"};
        o.root = "result";
        CHECK_EQ(sc::web::xml_to_json("<r><Result><Secret>1</Secret><Id>2</Id></Result></r>", o, f, sh, x), std::string{R"({"Id":"2"})"});
        x.nocase = false;
        CHECK_EQ(sc::web::xml_to_json("<r><Result><Secret>1</Secret><Id>2</Id></Result></r>", o, f, sh, x), std::string{"null"});
        x.nocase = true;
        const auto found = sc::web::xml_to_json_rows("<r><ROW>1</ROW><Row>2</Row></r>", "row", {}, {}, {}, x);
        CHECK_EQ(found.size(), std::size_t{2});
    }

    SECTION("extra.boolean_values and boolean_keys");
    {
        sc::web::xml_json_filter f;
        sc::web::xml_json_extra x;
        x.boolean_values = {{"Y", true}, {"N", false}};
        CHECK_EQ(sc::web::xml_to_json("<a><b>Y</b><c>N</c><d>Yes</d></a>", {}, f, {}, x), std::string{R"({"a":{"b":true,"c":false,"d":"Yes"}})"});
        x.boolean_keys = {"b"};
        CHECK_EQ(sc::web::xml_to_json("<a><b>Y</b><c>N</c></a>", {}, f, {}, x), std::string{R"({"a":{"b":true,"c":"N"}})"});
        x.boolean_keys.clear();
        f.string_keys = {"c"};
        CHECK_EQ(sc::web::xml_to_json(R"(<a f="Y"><c>N</c></a>)", {}, f, {}, x), std::string{R"({"a":{"@f":true,"c":"N"}})"});
    }

    SECTION("extra.number_format: za and en, under number_keys or where types are on");
    {
        sc::web::xml_json_options o;
        sc::web::xml_json_extra x;
        x.number_format = "za";
        x.number_keys = {"*"};
        CHECK_EQ(sc::web::xml_to_json("<a><b>R 1 500,00</b><c>1\xC2\xA0" "234 567</c><d>-R12,5</d><e>1 50</e><f>R</f><g>1500.25</g><h>007</h><i>12 345,</i></a>", o, {}, {}, x),
                 std::string{R"({"a":{"b":1500.00,"c":1234567,"d":-12.5,"e":"1 50","f":"R","g":1500.25,"h":"007","i":"12 345,"}})"});
        x.number_format = "en";
        CHECK_EQ(sc::web::xml_to_json("<a><b>$1,500.00</b><c>US$ 2,000</c><d>1,5</d><e>+3.5</e></a>", o, {}, {}, x),
                 std::string{R"({"a":{"b":1500.00,"c":2000,"d":"1,5","e":3.5}})"});
        x.number_keys.clear();
        CHECK_EQ(sc::web::xml_to_json("<a><b>$1,500</b></a>", o, {}, {}, x), std::string{R"({"a":{"b":"$1,500"}})"});
        o.types = true;
        CHECK_EQ(sc::web::xml_to_json("<a><b>$1,500</b></a>", o, {}, {}, x), std::string{R"({"a":{"b":1500}})"});
        x.number_format = "us";
        CHECK_THROWS_AS(sc::web::xml_to_json("<a/>", o, {}, {}, x), sc::web::error);
    }

    SECTION("extra.sort_keys: jsonb's order, the last of a key written twice");
    {
        sc::web::xml_json_shape sh;
        sc::web::xml_json_extra x;
        x.sort_keys = true;
        CHECK_EQ(sc::web::xml_to_json(R"(<r><ccc>1</ccc><b x="2"><zz>3</zz><a>4</a></b><aa><q>"x</q></aa><a>5</a></r>)", {}, {}, sh, x),
                 std::string{R"({"r":{"a":"5","b":{"a":"4","@x":"2","zz":"3"},"aa":{"q":"\"x"},"ccc":"1"}})"});
        sh.rename = {{"one", "k"}, {"two", "k"}};
        CHECK_EQ(sc::web::xml_to_json("<r><one>1</one><two>2</two></r>", {}, {}, sh, x), std::string{R"({"r":{"k":"2"}})"});
        sh.rename.clear();
        const auto sorted_rows = sc::web::xml_to_json_rows("<r><i><b>1</b><a>2</a></i></r>", "i", {}, {}, sh, x);
        CHECK_EQ(sorted_rows.size(), std::size_t{1});
        CHECK_EQ(sorted_rows.back(), std::string{R"({"a":"2","b":"1"})"});
    }

    SECTION("xml_value: the first match's text, or an attribute's, streamed");
    {
        const std::string doc = R"(<r xmlns:i="http://www.w3.org/2001/XMLSchema-instance"><Result><Vin> AB&amp;1 </Vin><V n="7"/><Nil i:nil="true">x</Nil>)"
                                R"(<Deep><x>a</x><y>b</y></Deep><Blank> </Blank></Result></r>)";
        CHECK_EQ(sc::web::xml_value(doc, "Vin").value_or("-"), std::string{" AB&1 "});
        sc::web::xml_json_filter f;
        f.trim = true;
        CHECK_EQ(sc::web::xml_value(doc, "Result/Vin", {}, f).value_or("-"), std::string{"AB&1"});
        CHECK_EQ(sc::web::xml_value(doc, "/r/Result/Vin", {}, f).value_or("-"), std::string{"AB&1"});
        CHECK(!sc::web::xml_value(doc, "/Result/Vin").has_value());
        CHECK_EQ(sc::web::xml_value(doc, "V/@n").value_or("-"), std::string{"7"});
        CHECK_EQ(sc::web::xml_value(doc, "@n").value_or("-"), std::string{"7"});
        CHECK(!sc::web::xml_value(doc, "V/@m").has_value());
        CHECK(!sc::web::xml_value(doc, "Nil").has_value());
        CHECK(!sc::web::xml_value(doc, "Blank").has_value());
        CHECK(!sc::web::xml_value(doc, "Missing").has_value());
        CHECK_EQ(sc::web::xml_value(doc, "Deep").value_or("-"), std::string{"ab"});
        sc::web::xml_json_extra x;
        x.nocase = true;
        CHECK_EQ(sc::web::xml_value(doc, "vin", {}, f, x).value_or("-"), std::string{"AB&1"});
        CHECK_EQ(sc::web::xml_value("<a><b>1</b><c>", "b").value_or("-"), std::string{"1"}); // the rest is never read
        CHECK_THROWS_AS(sc::web::xml_value("<a><c></a><b>1</b>", "b"), sc::web::error);
        CHECK_THROWS_AS(sc::web::xml_value("not xml", "b"), sc::web::error);
        CHECK_THROWS_AS(sc::web::xml_value(doc, ""), sc::web::error);
    }

    SECTION("xml_json_keys: paths, types and counts in the order first seen");
    {
        const auto keys = sc::web::xml_json_keys(R"(<r><i n="1"><a>x</a><b/></i><i><a></a><a>y</a></i><e>  </e></r>)");
        std::string all;
        for (const auto &key: keys) all += key.path + " " + key.type + " " + std::to_string(key.count) + "\n";
        CHECK_EQ(all, std::string{"/r object 1\n/r/i array 1\n/r/i/@n string 1\n/r/i/a string 1\n/r/i/b null 1\n/r/i/a array 1\n/r/e null 1\n"});
        sc::web::xml_json_filter f;
        f.strip_empty = true;
        CHECK_EQ(sc::web::xml_json_keys("<r><a/></r>", {}, f).size(), std::size_t{0});
        const auto empty_keys = sc::web::xml_json_keys(R"(<r a=""/>)");
        CHECK_EQ(empty_keys.size(), std::size_t{2});
        CHECK_EQ(empty_keys.back().type, std::string{"empty"});
    }

    SECTION("xml_json_error: the message as JSON");
    CHECK_EQ(sc::web::xml_json_error("sc::web: bad \"x\"\n (line 1)"), std::string{R"j({"error":"bad \"x\"\n (line 1)"})j"});
    try {
        (void) json("<a><b></a>");
    } catch (const sc::web::error &e) {
        CHECK(sc::web::xml_json_error(e.what()).starts_with(R"({"error":")"));
    }

    SECTION("Streamed rows: the same as the tree gave, mistakes after the last row still throw");
    {
        CHECK_EQ(rows("<r><i>1</i><x><i><i>2</i></i></x></r>", "i"), std::string{"\"1\"\n{\"i\":\"2\"}\n"});
        CHECK_THROWS_AS(rows("<r><i>1</i><b></r>", "i"), sc::web::error);
        CHECK_EQ(rows(R"(<!DOCTYPE a [<!ENTITY x "inner">]><a><i>[&x;]</i></a>)", "i"), std::string{"\"[inner]\"\n"});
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
