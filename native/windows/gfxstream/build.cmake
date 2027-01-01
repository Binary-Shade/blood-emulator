# Run from the repository root after loading scripts/env.ps1.
cmake_minimum_required(VERSION 3.20)
include("${CMAKE_CURRENT_LIST_DIR}/revision.cmake")
set(hash 6446bbd2f340d78de587be6ba9c88be64a76d3fa9817181011fab0c180869504)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(cache "${root}/.tools/gfx")
set(src "${cache}/gfxstream-${rev}")
set(zip "${cache}/backend.zip")
set(bin "${root}/out/gfxstream")
set(check "${root}/out/gfx-check")
file(MAKE_DIRECTORY "${cache}")
if(NOT EXISTS "${zip}")
    file(DOWNLOAD "https://codeload.github.com/google/gfxstream/zip/${rev}" "${zip}"
         TLS_VERIFY ON EXPECTED_HASH SHA256=${hash})
endif()
file(SHA256 "${zip}" actual)
if(NOT actual STREQUAL hash)
    message(FATAL_ERROR "Unexpected gfxstream archive checksum in ${zip}")
endif()
if(NOT EXISTS "${src}/.extracted")
    # Exclude the CI symlink so extraction works without Windows developer mode.
    execute_process(COMMAND "$ENV{SystemRoot}/System32/tar.exe" -xf "${zip}" --exclude "*/.kokoro/continuous.cfg"
                    WORKING_DIRECTORY "${cache}" COMMAND_ERROR_IS_FATAL ANY)
    file(TOUCH "${src}/.extracted")
endif()
set(opts -G Ninja -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_BUILD_TYPE=Release)
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${src}" -B "${bin}" ${opts}
                -DCMAKE_C_COMPILER=clang-cl COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${bin}" --target gfxstream_backend -j 3
                COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}" -B "${check}"
                ${opts} COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${check}" -j 3 COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${check}" -V COMMAND_ERROR_IS_FATAL ANY)
