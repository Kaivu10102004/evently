cmake_minimum_required(VERSION 3.16)
project(evently_server LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(EVENTLY_SANITIZE "Enable address and undefined behavior sanitizers" OFF)
find_package(json-c CONFIG REQUIRED)
find_package(SQLite3 3.38 REQUIRED)
find_package(OpenSSL 1.1.1 REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
find_package(llhttp CONFIG QUIET)
if(TARGET llhttp::llhttp_shared)
    set(EVENTLY_LLHTTP llhttp::llhttp_shared)
elseif(TARGET llhttp::llhttp_static)
    set(EVENTLY_LLHTTP llhttp::llhttp_static)
else()
    find_path(LLHTTP_INCLUDE_DIR llhttp.h PATH_SUFFIXES llhttp)
    find_library(LLHTTP_LIBRARY NAMES llhttp)
    if(NOT LLHTTP_INCLUDE_DIR OR NOT LLHTTP_LIBRARY)
        message(FATAL_ERROR "Install llhttp (headers and library) to build Evently")
    endif()
    add_library(evently_llhttp UNKNOWN IMPORTED)
    set_target_properties(evently_llhttp PROPERTIES
        IMPORTED_LOCATION "${LLHTTP_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LLHTTP_INCLUDE_DIR}")
    set(EVENTLY_LLHTTP evently_llhttp)
endif()

add_compile_definitions(_POSIX_C_SOURCE=200809L)
add_compile_options(-Wall -Wextra -Wpedantic)
if(EVENTLY_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

add_library(evently_jsonl STATIC
    src/jsonl.c src/accounts.c src/admin.c src/events.c src/requests.c src/social.c src/database.c src/support.c)
target_link_libraries(evently_jsonl PUBLIC json-c::json-c SQLite::SQLite3 OpenSSL::Crypto)

add_executable(evently-server src/main.c src/workers.c src/http.c src/web_trace.c src/exchanges.c)
target_link_libraries(evently-server PRIVATE evently_jsonl Threads::Threads ${EVENTLY_LLHTTP})
add_executable(evently-tcp tools/tcp_client.c)
target_link_libraries(evently-tcp PRIVATE json-c::json-c)

include(CTest)
if(BUILD_TESTING)
    add_executable(test-jsonl tests/jsonl_test.c)
    target_link_libraries(test-jsonl PRIVATE evently_jsonl)
    add_test(NAME jsonl-envelope COMMAND test-jsonl)
    add_executable(test-services tests/services_test.c)
    target_link_libraries(test-services PRIVATE evently_jsonl)
    add_test(NAME services COMMAND test-services)

    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME tcp-stream COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/tcp_test.py"
            "$<TARGET_FILE:evently-server>" "$<TARGET_FILE:evently-tcp>")
        set_tests_properties(tcp-stream PROPERTIES TIMEOUT 30)
    endif()
endif()
