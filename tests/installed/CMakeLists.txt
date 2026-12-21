cmake_minimum_required(VERSION 3.22)
project(LoomPlatformToolAcceptance LANGUAGES CXX)
if(MSVC AND PLUGIN_RUNTIME_MSVC_SHOWINCLUDES_PREFIX)
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "${PLUGIN_RUNTIME_MSVC_SHOWINCLUDES_PREFIX}")
endif()
include(CTest)
find_package(WorkbenchHost 2.2.8 EXACT CONFIG REQUIRED)
find_package(PluginRuntime 1.0.0 EXACT CONFIG REQUIRED COMPONENTS Ui)
find_package(LoomAiContracts 3.2.0 EXACT CONFIG REQUIRED)
find_package(LoomPlatformContracts 1.2.0 EXACT CONFIG REQUIRED)
find_package(Qt5 5.15.2 EXACT CONFIG REQUIRED COMPONENTS Widgets)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)

# 只复用测试宿主和样例业务的公开测试接口。正式插件不链接其他仓的私有目标。
set(LLM_SOURCE "" CACHE PATH "Loom-AI-LLM source")
set(PLATFORM_SOURCE "" CACHE PATH "Loom-Platform source")
set(LOOM_SOURCE "" CACHE PATH "Loom source at the tested host commit")
set(LOOM_AI_TEST_LIVE_VLLM "" CACHE STRING "Local model with function calling, empty for offline only")
set(LOOM_AI_TEST_PORT 8000 CACHE STRING "Loopback vLLM port")
set(helpers "${LLM_SOURCE}/tests/integration")
set(packages "${LOOM_AI_TEST_PACKAGES}")
set(runtime "${LOOM_AI_TEST_RUNTIME}")
foreach(pkg IN ITEMS loom_ai_llm loom_ai_ui loom_ai_session loom_ai_agent loom_ai_harness loom_ai_capability_bridge
        loom_platform_permission loom_platform_capability loom_platform_task loom_platform_storage loom_platform_observability
        sample_document sample_stats sample_export sample_script sample_menu)
    if(NOT EXISTS "${packages}/${pkg}.pluginpkg")
        message(FATAL_ERROR "Missing installed fixture ${pkg}")
    endif()
endforeach()
# 复用运行目录校验，仅抑制本仓不执行的开始页用例。
set(LOOM_AI_TEST_PACKAGES "")
add_subdirectory("${helpers}/start" host EXCLUDE_FROM_ALL)
add_executable(platform_installed main.cpp scenario.cpp export.cpp services.cpp
    "${helpers}/installed_host.cpp" "${helpers}/start/p2_cases.cpp")
target_include_directories(platform_installed PRIVATE "${helpers}" "${LOOM_SOURCE}/tests/host/live"
    "${PLATFORM_SOURCE}/tests/native")
target_link_libraries(platform_installed PRIVATE loom_installed_test_host Loom::Contracts)
target_compile_definitions(platform_installed PRIVATE LOOM_AI_TEST_PORT=${LOOM_AI_TEST_PORT})

function(installed_environment mode)
    set_tests_properties(platform.${mode} PROPERTIES
        TIMEOUT 240
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt5::Core>;PATH=path_list_prepend:${runtime}")
endfunction()
function(wire_test mode)
    add_test(NAME platform.${mode} COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/wire.py"
        "$<TARGET_FILE:platform_installed>" "${runtime}" "${packages}" "${helpers}/start" "${mode}"
        "${LOOM_AI_TEST_LIVE_VLLM}" "${LOOM_AI_TEST_PORT}")
    installed_environment(${mode})
endfunction()
foreach(mode IN ITEMS allow denied withhold invalid unlisted cancelled reissued detached
        export export-cancel export-late services crash-dispatched crash-committed crash-receipt)
    wire_test(${mode})
endforeach()
if(LOOM_AI_TEST_LIVE_VLLM)
    wire_test(live)
    wire_test(export-live)
    wire_test(services-live)
endif()

set(LOOM_AI_TEST_RESTART_PACKAGES "" CACHE PATH "Isolated successors for restart-only consumers")
if(LOOM_AI_TEST_RESTART_PACKAGES)
    foreach(key IN ITEMS ui capability_bridge harness session llm agent)
        if(NOT EXISTS "${LOOM_AI_TEST_RESTART_PACKAGES}/loom_ai_${key}.pluginpkg")
            message(FATAL_ERROR "Missing restart fixture: ${key}")
        endif()
        add_test(NAME platform.restart-${key} COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/restart.py"
            "$<TARGET_FILE:platform_installed>" "${runtime}" "${packages}" "${LOOM_AI_TEST_RESTART_PACKAGES}" "${key}")
        installed_environment(restart-${key})
    endforeach()
endif()
