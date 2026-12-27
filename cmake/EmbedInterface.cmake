# Packs the translations of the interface into a zip and writes it as C++:
# cmake -DFOLDER=data/interface -DOUTPUT=InterfaceFiles.cpp -P EmbedInterface.cmake

file(GLOB files RELATIVE ${FOLDER} ${FOLDER}/*.json)
list(SORT files)

# The English texts go in once, as en.json, and the translations as an array in the same order: half the size. A file
# with other texts than the first one goes in as it is.
set(packed ${OUTPUT}.files)
file(REMOVE_RECURSE ${packed})
file(MAKE_DIRECTORY ${packed})
set(string "\"(\\\\.|[^\"\\\\])*\"")

set(LANGUAGES "")
foreach(file IN LISTS files)
    get_filename_component(code ${file} NAME_WLE)
    file(READ ${FOLDER}/${file} document)
    string(JSON name GET "${document}" name)
    string(JSON english GET "${document}" english)
    string(APPEND LANGUAGES "\t\t{ \"${code}\", \"${name}\", \"${english}\" },\n")

    string(FIND "${document}" "\"texts\": {" start)
    string(SUBSTRING "${document}" ${start} -1 texts)
    string(REPLACE "\"texts\": {" "{ \"texts\": [" texts "${texts}")
    string(REGEX REPLACE "}([\n ]*}[\n ]*)$" "]\\1" texts "${texts}")
    string(REGEX REPLACE "(\n *${string}): ${string}" "\\1" keys "${texts}")
    if(NOT DEFINED all_keys)
        set(all_keys "${keys}")
        file(WRITE ${packed}/en.json "${keys}")
    endif()
    if(keys STREQUAL all_keys)
        string(REGEX REPLACE "\n *${string}: (${string})" "\n\\2" document "${texts}")
    endif()
    file(WRITE ${packed}/${file} "${document}")
endforeach()

# The same bytes from the same files, whatever their dates.
file(GLOB files RELATIVE ${packed} ${packed}/*.json)
list(SORT files)
execute_process(
    COMMAND ${CMAKE_COMMAND} -E tar cf ${OUTPUT}.zip --format=zip
            "--mtime=2000-01-01 00:00:00 UTC" -- ${files}
    WORKING_DIRECTORY ${packed} COMMAND_ERROR_IS_FATAL ANY)
file(REMOVE_RECURSE ${packed})

# A string literal: compilers take minutes and gigabytes for an array this long.
file(READ ${OUTPUT}.zip bytes HEX)
file(SIZE ${OUTPUT}.zip size)
string(REGEX REPLACE "(..)" "\\\\x\\1" bytes "${bytes}")
string(REPEAT "." 128 line)
string(REGEX REPLACE "(${line})" "\\1\"\n\t\t\"" bytes "${bytes}")

file(
    WRITE ${OUTPUT}
    "// Made by cmake/EmbedInterface.cmake.\n"
    "#include \"InterfaceFiles.h\"\n\n"
    "namespace lexiglance::text\n{\n\n"
    "\tstatic constexpr BuiltinLanguage languages[] = {\n${LANGUAGES}\t};\n\n"
    "\tconst std::span<const BuiltinLanguage> builtin_languages( languages );\n\n"
    "\tconst std::string_view builtin_files(\n\t\t\"${bytes}\",\n\t\t${size}\n\t);\n\n"
    "} // namespace lexiglance::text\n")
