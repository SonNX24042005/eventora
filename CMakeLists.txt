cmake_minimum_required(VERSION 3.20)

project(eventora VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(EVENTORA_ENABLE_COVERAGE "Bật cờ --coverage cho các thư viện lõi để đo độ bao phủ" OFF)
option(EVENTORA_BUILD_TESTS "Biên dịch các bộ unit test và đăng ký CTest" ON)
option(EVENTORA_ENABLE_WERROR "Coi mọi cảnh báo biên dịch là lỗi (-Werror)" OFF)
option(EVENTORA_BUILD_UI "Biên dịch giao diện nếu có GTK 4" ON)

find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)
if(TARGET SQLite3::SQLite3)
    set(EVENTORA_SQLITE3_TARGET SQLite3::SQLite3)
else()
    set(EVENTORA_SQLITE3_TARGET SQLite::SQLite3)
endif()
find_package(OpenSSL REQUIRED COMPONENTS Crypto SSL)

function(eventora_apply_warnings target_name)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
        if(EVENTORA_ENABLE_WERROR)
            target_compile_options(${target_name} PRIVATE -Werror)
        endif()
    endif()
endfunction()

function(eventora_enable_coverage target_name)
    if(EVENTORA_ENABLE_COVERAGE)
        if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(${target_name} PRIVATE -O0 -g --coverage)
            if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
                target_compile_options(${target_name} PRIVATE -fprofile-update=atomic)
            endif()
            target_link_options(${target_name} PUBLIC --coverage)
        else()
            message(WARNING "EVENTORA_ENABLE_COVERAGE chỉ hỗ trợ trình biên dịch GCC hoặc Clang")
        endif()
    endif()
endfunction()

# 1. Tầng tiện ích dùng chung (common)
add_library(eventora_common STATIC
    src/common/clock.c
)
target_include_directories(eventora_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
eventora_apply_warnings(eventora_common)
eventora_enable_coverage(eventora_common)

# 2. Tầng giao thức và đóng khung bản tin dùng chung (protocol)
add_library(eventora_protocol STATIC
    src/protocol/protocol.c
    src/protocol/stream.c
)
target_include_directories(eventora_protocol PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(eventora_protocol PUBLIC
    eventora_common
)
eventora_apply_warnings(eventora_protocol)
eventora_enable_coverage(eventora_protocol)

# Nhúng cùng khối DDL mà tests/schema/check_schema.py kiểm chứng.
set(schema_doc "${CMAKE_CURRENT_SOURCE_DIR}/docs/DATABASE_SCHEMA.md")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${schema_doc}")
file(READ "${schema_doc}" schema_text)
string(REGEX MATCH "-- schema: eventora,[^`]+" schema_sql "${schema_text}")
if(NOT schema_sql MATCHES "PRAGMA user_version = 1;[\r\n]+COMMIT;[\r\n]+$")
    message(FATAL_ERROR "Không tìm thấy lược đồ Eventora phiên bản 1")
endif()
# Dùng mảng byte vì DDL dài hơn giới hạn chuỗi 4095 byte của C11.
string(HEX "${schema_sql}" schema_hex)
string(REGEX REPLACE "(..)" "0x\\1," schema_bytes "${schema_hex}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/schema.inc" CONTENT "${schema_bytes}0\n")

# 3. Tầng lõi server
add_library(eventora_server_core STATIC
    src/server/server_config.c
    src/server/net/listener.c
    src/server/net/peer.c
    src/server/net/push.c
    src/server/net/pool.c
    src/server/net/loop.c
    src/server/net/sessions.c
    src/server/service/accounts.c
    src/server/service/credentials.c
    src/server/service/friends.c
    src/server/service/events.c
    src/server/storage/account_queries.c
    src/server/storage/database.c
    src/server/storage/friend_queries.c
    src/server/storage/event_queries.c
    src/server/storage/users.c
    src/server/log/logger.c
)
target_include_directories(eventora_server_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
)
target_link_libraries(eventora_server_core
    PUBLIC
        eventora_protocol
        eventora_common
        ${EVENTORA_SQLITE3_TARGET}
    PRIVATE
        Threads::Threads
        OpenSSL::Crypto
        OpenSSL::SSL
)
eventora_apply_warnings(eventora_server_core)
eventora_enable_coverage(eventora_server_core)

# 4. Thư viện lõi phía client (libeventora_client)
add_library(eventora_client STATIC
    src/client/client.c
    src/client/session.c
)
target_include_directories(eventora_client PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(eventora_client
    PUBLIC
        eventora_protocol
        eventora_common
    PRIVATE
        Threads::Threads
        OpenSSL::Crypto
        OpenSSL::SSL
)
eventora_apply_warnings(eventora_client)
eventora_enable_coverage(eventora_client)

# 5. Chương trình thực thi (server và CLI)
add_executable(eventora_server
    src/server/main.c
)
target_link_libraries(eventora_server PRIVATE
    eventora_server_core
)
eventora_apply_warnings(eventora_server)

add_executable(eventora_cli
    src/cli/main.c
)
target_link_libraries(eventora_cli PRIVATE
    eventora_client
)
eventora_apply_warnings(eventora_cli)

if(EVENTORA_BUILD_UI)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(GTK4 QUIET IMPORTED_TARGET gtk4>=4.8)
    endif()
    if(TARGET PkgConfig::GTK4)
        add_library(eventora_desktop STATIC
            src/ui/channel.c
            src/ui/window.c
            src/ui/dashboard.c
            src/ui/editor.c
        )
        target_include_directories(eventora_desktop PUBLIC src/ui)
        target_link_libraries(eventora_desktop PUBLIC eventora_client PkgConfig::GTK4)
        eventora_apply_warnings(eventora_desktop)
        eventora_enable_coverage(eventora_desktop)
        add_executable(eventora_ui src/ui/main.c)
        target_link_libraries(eventora_ui PRIVATE eventora_desktop)
        eventora_apply_warnings(eventora_ui)
    else()
        message(WARNING "Thiếu pkg-config hoặc GTK >= 4.8. Bỏ qua eventora_ui, xem docs/RUN_UI.md")
    endif()
endif()

# 6. Kiểm thử đơn vị và kiểm chứng lược đồ qua CTest
if(EVENTORA_BUILD_TESTS)
    enable_testing()

    function(eventora_add_unit_test test_name source_file)
        add_executable(${test_name} ${source_file})
        target_include_directories(${test_name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit
        )
        target_link_libraries(${test_name} PRIVATE ${ARGN})
        eventora_apply_warnings(${test_name})
        add_test(NAME ${test_name} COMMAND ${test_name})
    endfunction()

    eventora_add_unit_test(unit_common tests/unit/test_common.c eventora_common)
    eventora_add_unit_test(unit_protocol tests/unit/test_protocol.c eventora_protocol)
    eventora_add_unit_test(unit_server_config tests/unit/test_server_config.c eventora_server_core)
    eventora_add_unit_test(unit_logger tests/unit/test_logger.c eventora_server_core Threads::Threads)
    eventora_add_unit_test(unit_client tests/unit/test_client.c eventora_client)
    eventora_add_unit_test(unit_tcp tests/unit/test_tcp.c eventora_server_core eventora_client)
    eventora_add_unit_test(unit_ping tests/unit/test_ping.c eventora_server_core eventora_client Threads::Threads)
    eventora_add_unit_test(unit_pool tests/unit/test_pool.c eventora_server_core Threads::Threads)
    eventora_add_unit_test(unit_storage tests/unit/test_storage.c eventora_server_core Threads::Threads)
    eventora_add_unit_test(unit_auth tests/unit/test_auth.c eventora_server_core)
    eventora_add_unit_test(unit_push tests/unit/test_push.c eventora_server_core eventora_client)
    eventora_add_unit_test(unit_events tests/unit/test_events.c eventora_server_core)
    foreach(suite IN ITEMS send respond unfriend lists)
        eventora_add_unit_test(unit_friends_${suite} tests/unit/test_friends_${suite}.c eventora_server_core)
        set_tests_properties(unit_friends_${suite} PROPERTIES TIMEOUT 10)
    endforeach()
    eventora_add_unit_test(integration_server_io tests/integration/test_server_io.c eventora_server_core eventora_client)
    set_tests_properties(unit_tcp unit_ping unit_pool unit_storage unit_auth unit_push integration_server_io PROPERTIES TIMEOUT 10)

    add_test(NAME smoke_server_version COMMAND eventora_server --version)
    add_test(NAME smoke_cli_version COMMAND eventora_cli --version)

    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND)
        add_test(NAME integration_accounts
            COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_accounts.py
                    $<TARGET_FILE:integration_server_io>)
        add_test(NAME integration_friends
            COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_friends.py
                    $<TARGET_FILE:integration_server_io>)
        add_test(NAME integration_events
            COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_events.py
                    $<TARGET_FILE:integration_server_io>)
        set_tests_properties(integration_accounts integration_friends integration_events PROPERTIES TIMEOUT 75)
        if(TARGET eventora_desktop)
            find_program(XVFB_RUN xvfb-run)
            find_program(XAUTH xauth)
            if(XVFB_RUN AND XAUTH)
                add_executable(integration_ui tests/integration/test_ui.c)
                target_link_libraries(integration_ui PRIVATE eventora_desktop)
                eventora_apply_warnings(integration_ui)
                add_test(NAME integration_ui
                    COMMAND ${XVFB_RUN} -a $<TARGET_FILE:Python3::Interpreter> -B
                            ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_ui.py
                            $<TARGET_FILE:integration_server_io> $<TARGET_FILE:integration_ui>)
                set_tests_properties(integration_ui PROPERTIES TIMEOUT 60
                    ENVIRONMENT "GTK_A11Y=none;GSK_RENDERER=cairo;GDK_BACKEND=x11;G_DEBUG=fatal-criticals")
            else()
                message(STATUS "Cần xvfb-run và xauth để kiểm thử giao diện")
            endif()
        endif()
        add_test(
            NAME schema_check
            COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/schema/check_schema.py
        )
    else()
        message(WARNING "Không tìm thấy Python3 nên CTest bỏ qua các kiểm thử Python và giao diện")
    endif()
endif()

# 7. Mục tiêu tiện ích sinh báo cáo độ bao phủ bằng scripts/coverage.sh
if(EVENTORA_ENABLE_COVERAGE)
    add_custom_target(coverage
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/coverage.sh ${CMAKE_BINARY_DIR} 90
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Chạy kiểm thử và xuất báo cáo độ bao phủ LCOV"
        USES_TERMINAL
    )
endif()
