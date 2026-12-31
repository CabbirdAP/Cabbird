# Host libraries. The runtime kernel is independent of the renderer and Unity adapter.

# Dependencies have already been configured. Let Cabbird targets select their
# exception model without Ninja also passing the toolchain's default /EHsc.
string(REGEX REPLACE "(^| )/EHsc( |$)" " " CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
# Keep the toolchain's /Ob1 except for ImGui, which requests /Ob2 below.
if(CMAKE_CXX_FLAGS_RELWITHDEBINFO MATCHES "(^| )/Ob1( |$)")
    string(REGEX REPLACE "(^| )/Ob1( |$)" " " CMAKE_CXX_FLAGS_RELWITHDEBINFO
        "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
    add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:RelWithDebInfo>,$<NOT:$<STREQUAL:$<TARGET_PROPERTY:NAME>,cabbird_imgui>>>:/Ob1>")
endif()

if(NOT CABBIRD_LITERAL_KEY)
    string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef cabbird_literal_key_hex)
    set(CABBIRD_LITERAL_KEY "0x${cabbird_literal_key_hex}ULL" CACHE STRING "Per-build literal key")
endif()

set(CABBIRD_DEFS UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    CABBIRD_LITERAL_KEY=${CABBIRD_LITERAL_KEY})

set(CABBIRD_IMGUI_CORE_SOURCES
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
)
set(CABBIRD_IMGUI_DX11_SOURCES
    "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp"
)

set(CABBIRD_IMGUI_WIN32_SOURCES
    "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp"
)

# Backend shaders are compiled offline by abc_render_shaders.
set_source_files_properties("${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp"
    PROPERTIES COMPILE_DEFINITIONS "D3DCompile=CabbirdImguiD3DCompile")
add_library(cabbird_imgui STATIC ${CABBIRD_IMGUI_CORE_SOURCES}
    ${CABBIRD_IMGUI_DX11_SOURCES})
add_dependencies(cabbird_imgui abc_render_shaders)
target_include_directories(cabbird_imgui PUBLIC "${imgui_SOURCE_DIR}")
# In non-Debug builds the font worker uses an isolated atlas. Keep ImGui's
# per-context allocation debugger (which touches GImGui) on the Debug path only.
target_compile_definitions(cabbird_imgui PUBLIC ${CABBIRD_DEFS}
    "$<$<NOT:$<CONFIG:Debug>>:IMGUI_DISABLE_DEBUG_TOOLS>")
target_compile_options(cabbird_imgui PRIVATE /W3 /EHsc "$<$<CONFIG:RelWithDebInfo>:/Ob2>")

add_library(cabbird_ui INTERFACE)
target_link_libraries(cabbird_ui INTERFACE abc_ui abc_render_dx11)
target_include_directories(cabbird_ui INTERFACE include)
target_compile_definitions(cabbird_ui INTERFACE ${CABBIRD_DEFS})

add_library(cabbird_runtime INTERFACE)
target_link_libraries(cabbird_runtime INTERFACE abc_runtime abc_diagnostics)
target_include_directories(cabbird_runtime INTERFACE include)
target_compile_definitions(cabbird_runtime INTERFACE ${CABBIRD_DEFS})

set(CABBIRD_CORE_SOURCES
    src/core/log.cpp
    src/core/options.cpp
    src/core/status.cpp)
add_library(cabbird_core STATIC ${CABBIRD_CORE_SOURCES})
target_include_directories(cabbird_core PUBLIC include src/core "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends")
target_compile_definitions(cabbird_core PUBLIC ${CABBIRD_DEFS} CABBIRD_IMGUI_NO_WIN32)
target_compile_options(cabbird_core PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /EHsc>)
target_link_libraries(cabbird_core PUBLIC abc_render abc_render_dx11
    d3d11 dxgi dxguid cabbird_imgui cabbird_ui abc_runtime abc_hook abc_platform_windows
    abc_services abc_i18n abc_diagnostics abc_repository abc_plugin_host)

add_library(cabbird_plugin STATIC src/plugin/plugin_load_policy.cpp)
target_link_libraries(cabbird_plugin PUBLIC abc_plugin_host PRIVATE abc_tls_free_compile_options)
target_include_directories(cabbird_plugin PUBLIC include)
target_compile_options(cabbird_plugin PRIVATE /EHsc)
target_compile_definitions(cabbird_plugin PUBLIC ${CABBIRD_DEFS})

add_library(cabbird_manual_map INTERFACE)
target_link_libraries(cabbird_manual_map INTERFACE abc_launcher)
target_include_directories(cabbird_manual_map INTERFACE include)
target_compile_definitions(cabbird_manual_map INTERFACE ${CABBIRD_DEFS})

add_library(cabbird_mem INTERFACE)
target_include_directories(cabbird_mem INTERFACE include)
target_compile_definitions(cabbird_mem INTERFACE ${CABBIRD_DEFS})
target_link_libraries(cabbird_mem INTERFACE abc_engine_unity)

set(CABBIRD_PORTED_SOURCES
    src/ui/platform_host_product.cpp
    src/ui/platform_notice_source.cpp
    src/game/azur/azur_unity_adapter.cpp
    src/game/azur/azur_unity_profile_policy.cpp
    src/game/azur/azur_plugin_capabilities.cpp
    src/game/azur/azur_plugin_service_extension.cpp
    src/game/azur/azur_profile_runtime.cpp
    src/game/azur/azur_player_binding.cpp
    src/launcher/configuration.cpp)
add_library(cabbird_ported STATIC ${CABBIRD_PORTED_SOURCES})
target_include_directories(cabbird_ported PUBLIC include
    PRIVATE "${minhook_SOURCE_DIR}/src/hde")
target_compile_definitions(cabbird_ported PUBLIC ${CABBIRD_DEFS})
target_compile_options(cabbird_ported PRIVATE /W3 /EHsc)
target_link_libraries(cabbird_ported PUBLIC
    abc_runtime abc_platform_memory abc_platform_windows abc_services abc_i18n abc_diagnostics abc_repository abc_plugin_host
    bcrypt winhttp shell32 ole32 pathcch shlwapi dbghelp ws2_32 comdlg32
    cabbird_plugin
    cabbird_ui
    nlohmann_json::nlohmann_json
    nlohmann_json_schema_validator::validator
    cabbird_imgui
)
target_link_libraries(cabbird_ported PRIVATE cabbird_mem minhook)

if(CABBIRD_ENABLE_ASAN AND TARGET abc_plugin_host)
    target_compile_definitions(abc_plugin_host PRIVATE ABC_ENABLE_ASAN=1)
endif()

target_link_libraries(cabbird_ported PUBLIC abc_ui abc_engine_unity)
