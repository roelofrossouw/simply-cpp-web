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
