# The same assembled tree is used by the build and GameRuntime installation.
function(cabbird_add_combined_mod_engine target)
    set(CABBIRD_MOD_ENGINE_PACKAGE_DIR
        "${CMAKE_BINARY_DIR}/generated/combined-mod-engine")
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageModEngine.cmake")
    add_custom_target(${target}_combined_mod_engine
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}"
            "$<TARGET_FILE_DIR:${target}>/tools/AzurModManager/engines/combined"
        VERBATIM)
    add_dependencies(${target} ${target}_combined_mod_engine)
    install(DIRECTORY "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/"
        DESTINATION tools/AzurModManager/engines/combined
        COMPONENT GameRuntime)
endfunction()
