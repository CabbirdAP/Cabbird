# Public header-only C ABI SDK and its standalone CMake package.

add_library(cabbird_sdk INTERFACE)
add_library(Cabbird::sdk ALIAS cabbird_sdk)
set_target_properties(cabbird_sdk PROPERTIES EXPORT_NAME sdk)
target_include_directories(cabbird_sdk INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>")
target_compile_definitions(cabbird_sdk INTERFACE ${CABBIRD_DEFS})
target_compile_features(cabbird_sdk INTERFACE cxx_std_20)

if(CABBIRD_BUILD_TEST_FIXTURES)
    set(cabbird_abi_baseline "${CMAKE_CURRENT_SOURCE_DIR}/abi/cabbird-sdk-v1-windows-x64.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cabbird_abi_baseline}")
    file(READ "${cabbird_abi_baseline}" cabbird_abi)
    string(JSON cabbird_pointer_size GET "${cabbird_abi}" pointer_size)
    set(cabbird_abi_checks "static_assert(sizeof(void*) == ${cabbird_pointer_size});\n")
    string(JSON cabbird_struct_count LENGTH "${cabbird_abi}" structs)
    math(EXPR cabbird_last_struct "${cabbird_struct_count} - 1")
    foreach(struct_index RANGE 0 ${cabbird_last_struct})
        string(JSON abi_struct GET "${cabbird_abi}" structs ${struct_index})
        string(JSON abi_type GET "${abi_struct}" name)
        string(JSON abi_size GET "${abi_struct}" size)
        string(JSON abi_alignment GET "${abi_struct}" align)
        string(APPEND cabbird_abi_checks "CHECK_ABI_STRUCT(${abi_type}, ${abi_size}, ${abi_alignment})\n")

        string(JSON cabbird_field_count LENGTH "${abi_struct}" fields)
        if(cabbird_field_count GREATER 0)
            math(EXPR cabbird_last_field "${cabbird_field_count} - 1")
            foreach(field_index RANGE 0 ${cabbird_last_field})
                string(JSON abi_field GET "${abi_struct}" fields ${field_index})
                string(JSON abi_member GET "${abi_field}" name)
                string(JSON abi_offset GET "${abi_field}" offset)
                string(JSON abi_field_size GET "${abi_field}" size)
                string(APPEND cabbird_abi_checks
                    "CHECK_ABI_FIELD(${abi_type}, ${abi_member}, ${abi_offset}, ${abi_field_size})\n")
            endforeach()
        endif()
    endforeach()
    file(CONFIGURE OUTPUT "${CABBIRD_GENERATED_DIR}/cabbird_sdk_abi_checks.inc"
        CONTENT "${cabbird_abi_checks}" @ONLY)
    add_executable(cabbird_abi_snapshot apps/abi_snapshot/main.cpp)
    target_include_directories(cabbird_abi_snapshot PRIVATE "${CABBIRD_GENERATED_DIR}")
    target_link_libraries(cabbird_abi_snapshot PRIVATE Cabbird::sdk)
    target_compile_options(cabbird_abi_snapshot PRIVATE /EHsc)
    add_test(NAME cabbird_sdk_abi_snapshot COMMAND cabbird_abi_snapshot)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/sdk/CabbirdPlugin.cmake")

include(CMakePackageConfigHelpers)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sdk/CabbirdSDKConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/CabbirdSDKConfig.cmake"
    INSTALL_DESTINATION "lib/cmake/CabbirdSDK")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/CabbirdSDKConfigVersion.cmake"
    VERSION "${CABBIRD_VERSION_STRING}"
    COMPATIBILITY SameMajorVersion)

install(TARGETS cabbird_sdk EXPORT CabbirdSDKTargets COMPONENT SDK)
install(EXPORT CabbirdSDKTargets
    NAMESPACE Cabbird::
    DESTINATION "lib/cmake/CabbirdSDK" COMPONENT SDK)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/CabbirdSDKConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/CabbirdSDKConfigVersion.cmake"
    DESTINATION "lib/cmake/CabbirdSDK" COMPONENT SDK)
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sdk/CabbirdPlugin.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sdk/SyncPluginPackage.cmake"
    DESTINATION "lib/cmake/CabbirdSDK" COMPONENT SDK)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/cabbird/sdk/"
    DESTINATION "include/cabbird/sdk"
    COMPONENT SDK
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp"
    PATTERN "version.h" EXCLUDE)
install(FILES "${CABBIRD_GENERATED_SDK_INSTALL_INCLUDE_DIR}/cabbird/sdk/version.h"
    DESTINATION "include/cabbird/sdk"
    COMPONENT SDK)

# Ship the public contracts and standalone consumers with the headers.
install(FILES
    schemas/plugin-manifest.schema.json
    schemas/plugin-profile.schema.json
    schemas/plugin-enablement.schema.json
    schemas/repository-config.schema.json
    schemas/repository-index.schema.json
    DESTINATION "share/cabbird/schemas" COMPONENT SDK)
install(FILES abi/cabbird-sdk-v1-windows-x64.json
    DESTINATION "share/cabbird/abi" COMPONENT SDK)
install(FILES examples/CMakeLists.txt examples/README.md
    DESTINATION "share/cabbird/examples" COMPONENT SDK)
foreach(cabbird_sdk_example IN ITEMS hello_ui tick_counter reliable_config unity_entity_inspector)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/examples/${cabbird_sdk_example}/"
        DESTINATION "share/cabbird/examples/${cabbird_sdk_example}" COMPONENT SDK
        FILES_MATCHING PATTERN "*.c" PATTERN "*.cpp" PATTERN "*.h" PATTERN "*.hpp"
        PATTERN "*.json" PATTERN "*.md"
        PATTERN "build" EXCLUDE PATTERN ".build" EXCLUDE PATTERN "CMakeFiles" EXCLUDE)
endforeach()
