include("${CMAKE_CURRENT_LIST_DIR}/EmbedBytes.cmake")

# The scripts are named by the one that calls this, for the list of them is
# written in one place only.  A script that is found by a glob is a script
# that is put into the header without the build knowing of it.
if(NOT DEFINED SCRIPT_NAMES OR SCRIPT_NAMES STREQUAL "")
    message(FATAL_ERROR "EmbedPluginLua.cmake needs the names of the scripts")
endif()
string(REPLACE "," ";" script_names "${SCRIPT_NAMES}")
list(SORT script_names)
if(NOT script_names)
    message(FATAL_ERROR "No Lua modules found")
endif()

# The namespace the header puts its names in.  It is given by the one that
# calls this, for the header is not of one plugin only.
if(NOT DEFINED NAMESPACE OR NAMESPACE STREQUAL "")
    message(FATAL_ERROR "EmbedPluginLua.cmake needs the namespace of the header")
endif()

# The longest text that a compiler takes in one string literal is 65535
# bytes, and a script that is longer than that does not go into the header.
# The script says so here, for the message of the compiler is a mystery.
set(longest_literal 60000)

set(header "#pragma once\n#include <string_view>\nnamespace ${NAMESPACE} {\nstruct Source { std::string_view name; std::string_view text; };\n")
set(entries "")
foreach(name IN LISTS script_names)
    set(script "${SOURCE_DIR}/${name}")
    if(NOT EXISTS "${script}")
        message(FATAL_ERROR "The Lua module is not there: ${script}")
    endif()
    get_filename_component(stem "${script}" NAME_WE)
    if(NOT stem MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
        message(FATAL_ERROR "Invalid Lua module name: ${stem}")
    endif()
    file(READ "${script}" text)
    string(LENGTH "${text}" length)
    if(length GREATER longest_literal)
        message(FATAL_ERROR "The Lua module ${stem} is ${length} bytes, and a string literal holds 65535")
    endif()
    string(REPLACE "\r\n" "\n" text "${text}")
    cabbird_string_literals(literals "${text}")
    string(APPEND header "inline constexpr char k${stem}[] =\n${literals};\n")
    string(APPEND entries "{\"${stem}\", k${stem}},\n")
endforeach()
string(APPEND header "inline constexpr Source all[] = {\n${entries}};\n}\n")
file(WRITE "${OUTPUT}" "${header}")
