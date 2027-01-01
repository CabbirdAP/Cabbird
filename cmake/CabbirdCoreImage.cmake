# Production composition root, manual-map image policy and runtime resource staging.

add_library(cabbird_core_main_probe OBJECT EXCLUDE_FROM_ALL src/app/core_main.cpp)
target_link_libraries(cabbird_core_main_probe PRIVATE cabbird_core abc_core_host)
target_compile_options(cabbird_core_main_probe PRIVATE /EHsc)

add_library(cabbird_core_image SHARED
    src/app/core_main.cpp
    src/app/unity_runtime.cpp
    ${CABBIRD_IMGUI_WIN32_SOURCES}
    "${CABBIRD_PLATFORM_UI_RESOURCES_RC}"
)
target_include_directories(cabbird_core_image PRIVATE include src/core)
target_compile_definitions(cabbird_core_image PRIVATE ${CABBIRD_DEFS}
    IMGUI_IMPL_WIN32_DISABLE_GAMEPAD)
target_compile_options(cabbird_core_image PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /EHsc>)
set_target_properties(cabbird_core_image PROPERTIES
    OUTPUT_NAME "Cabbird.Core"
    PREFIX ""
    SUFFIX ".dll"
)
target_link_libraries(cabbird_core_image PRIVATE
    cabbird_runtime
    cabbird_core
    cabbird_mem
    abc_runtime
    abc_plugin_scope
    abc_hook
    abc_platform_memory abc_platform_windows abc_services abc_i18n abc_diagnostics abc_repository abc_bootstrap abc_plugin_host abc_core_host
    cabbird_ported
    cabbird_plugin
    cabbird_ui
    cabbird_imgui
)
target_link_options(cabbird_core_image PRIVATE "/EXPORT:CabbirdManualMapCxxThrow" "/INCLUDE:CabbirdManualMapCxxThrow")
add_dependencies(cabbird_core_image cabbird_runtime_resources)

# Cabbird.Core is manually mapped: loader-managed TLS and static-init guards
# cannot be used. Thread-local state uses the FLS-backed ThreadLocalValue.
set(CABBIRD_MANUAL_MAP_TLS_FREE_TARGETS
    abc_core_host
    abc_ui_materials abc_render_shader_bytecode
    cabbird_core_image
    cabbird_runtime
    cabbird_core
    cabbird_ported
    cabbird_plugin
    cabbird_ui
    cabbird_imgui
    cabbird_mem
    nlohmann_json_schema_validator
)
foreach(target IN LISTS CABBIRD_MANUAL_MAP_TLS_FREE_TARGETS)
    if(TARGET ${target})
        get_target_property(cabbird_tls_target_type ${target} TYPE)
        if(cabbird_tls_target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_options(${target} INTERFACE $<$<COMPILE_LANGUAGE:CXX>:/Zc:threadSafeInit->)
        else()
            target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/Zc:threadSafeInit->)
        endif()
    endif()
endforeach()
