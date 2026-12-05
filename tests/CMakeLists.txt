add_executable(samplecloud_tests
    fake_transport.h
    test.h
    test_basics.cpp
    test_client.cpp
    test_download.cpp
    test_main.cpp)
target_link_libraries(samplecloud_tests PRIVATE samplecloud::samplecloud)
if(MSVC)
    target_compile_options(samplecloud_tests PRIVATE /W4 /utf-8 /permissive-)
endif()
add_test(NAME samplecloud_tests COMMAND samplecloud_tests)
