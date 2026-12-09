// sc::web::php_unserialize_json: PHP's serialize() format as json_encode() would write it.
#include <sc/web/php_serialize.h>

#include "sc_test.h"

#include <string>

using namespace std::string_literals;

namespace {
    std::string json(const std::string &s) { return sc::web::php_unserialize_json(s); }
}

int main() {
    SECTION("Scalars");
    CHECK_EQ(json("N;"), std::string{"null"});
    CHECK_EQ(json("b:1;"), std::string{"true"});
    CHECK_EQ(json("b:0;"), std::string{"false"});
    CHECK_EQ(json("i:-42;"), std::string{"-42"});
    CHECK_EQ(json("d:0.1;"), std::string{"0.1"});
    CHECK_EQ(json("d:1.0E+25;"), std::string{"1e+25"});
    CHECK_EQ(json(R"(s:5:"a"b\c";)"), std::string{R"("a\"b\\c")"});
    CHECK_EQ(json("s:3:\"\xE2\x98\xBA\";"), std::string{"\"\xE2\x98\xBA\""});
    CHECK_EQ(json("s:2:\"\n\x01\";"), std::string{R"("\n\u0001")"});

    SECTION("Lists are arrays, other arrays objects");
    CHECK_EQ(json(R"(a:0:{})"), std::string{"[]"});
    CHECK_EQ(json(R"(a:2:{i:0;s:1:"x";i:1;b:1;})"), std::string{R"(["x",true])"});
    CHECK_EQ(json(R"(a:2:{i:1;s:1:"x";i:0;b:1;})"), std::string{R"({"1":"x","0":true})"});
    CHECK_EQ(json(R"(a:2:{i:0;a:1:{i:0;i:5;}i:1;a:1:{s:1:"k";N;}})"), std::string{R"([[5],{"k":null}])"});
    CHECK_EQ(json(R"(a:3:{s:14:"1WebLookupDate";s:2:"x;";s:6:"Result";a:1:{s:8:"response";s:7:"<a>1</a";}i:7;d:2.5;})"),
             std::string{R"({"1WebLookupDate":"x;","Result":{"response":"<a>1</a"},"7":2.5})"});

    SECTION("Objects: always objects, private and protected markers gone");
    CHECK_EQ(json(R"(O:8:"stdClass":0:{})"), std::string{"{}"});
    CHECK_EQ(json("O:1:\"A\":3:{s:1:\"a\";i:1;s:4:\"\0A\0b\";i:2;s:4:\"\0*\0c\";i:3;}"s), std::string{R"({"a":1,"b":2,"c":3})"});

    SECTION("Mistakes and what isn't read throw sc::web::error");
    CHECK_THROWS_AS(json(""), sc::web::error);
    CHECK_THROWS_AS(json("s:5:\"abc\";"), sc::web::error);
    CHECK_THROWS_AS(json("i:1;x"), sc::web::error);
    CHECK_THROWS_AS(json("d:INF;"), sc::web::error);
    CHECK_THROWS_AS(json("d:NAN;"), sc::web::error);
    CHECK_THROWS_AS(json("s:1:\"\xE9\";"), sc::web::error);
    CHECK_THROWS_AS(json(R"(a:1:{i:0;r:1;})"), sc::web::error);
    CHECK_THROWS_AS(json(R"(a:2:{i:0;i:1;})"), sc::web::error);
    TEST_SUMMARY();
}
