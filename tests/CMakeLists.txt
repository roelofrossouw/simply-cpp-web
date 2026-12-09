## TESTS ##
# What every test in this directory links against.
set(SC_TEST_LINK_LIBRARIES sc-web)

add_sc_test(xml LABELS unit)
add_sc_test(xml_json LABELS unit)
add_sc_test(php_serialize LABELS unit)
add_sc_test(style LABELS unit)
add_sc_test(html_entities LABELS unit)
add_sc_test(markdown LABELS unit)
