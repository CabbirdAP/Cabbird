# Assemble only the combined profile's immutable runtime inputs.
# Callers provide an output tree separate from both source directories.
set(cabbird_combined_files
    cabbird-engine.json
    d3dx.ini
    THIRD-PARTY-NOTICES.md
    Core/SSMT/Core.ini
    Core/APMIv1/main.ini
    Core/APMIv1/Helpers.ini
    Core/APMIv1/API.ini
    Core/APMIv1/MergedSkinning.ini
    Core/APMIv1/Shaders/MeshSkinner.hlsl
    Core/APMIv1/Shaders/GatherSkinBones.hlsl)

foreach(cabbird_engine_file IN LISTS cabbird_combined_files)
    configure_file(
        "${CABBIRD_MOD_ENGINE_ASSEMBLY_SOURCE_DIR}/${cabbird_engine_file}"
        "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/${cabbird_engine_file}" COPYONLY)
endforeach()

foreach(cabbird_engine_file IN ITEMS
        d3d11.dll
        AzurLua/AzurLuaBootstrap.dll
        AzurLua/AzurLuaHost.dll
        AzurLua/LICENSE
        AzurLua/runtime/bootstrap.lua)
    configure_file(
        "${cabbird_mod_engine_runtime_SOURCE_DIR}/bundle/engine/${cabbird_engine_file}"
        "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/${cabbird_engine_file}" COPYONLY)
endforeach()
configure_file(
    "${cabbird_mod_engine_runtime_SOURCE_DIR}/bundle/engine/APMI/main.ini"
    "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/Core/APMI/main.ini" COPYONLY)

foreach(cabbird_engine_license IN ITEMS COPYING.txt LICENSE.GPL.txt)
    configure_file(
        "${cabbird_mod_engine_runtime_SOURCE_DIR}/bundle/engine/3DMigoto/${cabbird_engine_license}"
        "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/licenses/3DMigoto/${cabbird_engine_license}" COPYONLY)
endforeach()
foreach(cabbird_engine_license IN ITEMS LICENSE THIRD-PARTY-NOTICES.md)
    configure_file(
        "${cabbird_mod_engine_runtime_SOURCE_DIR}/${cabbird_engine_license}"
        "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/licenses/AzurModManager/${cabbird_engine_license}" COPYONLY)
endforeach()

file(MAKE_DIRECTORY
    "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/Mods"
    "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/ShaderCache"
    "${CABBIRD_MOD_ENGINE_PACKAGE_DIR}/ShaderFixes")
