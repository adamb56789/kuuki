cmake_minimum_required(VERSION 3.28)
project(kuuki C)

set(CMAKE_C_STANDARD 11)

string(APPEND CMAKE_C_FLAGS_RELEASE " -march=x86-64-v3")

add_executable(ds_tests ds.h tests/ds_tests.c)
add_executable(get_latest_data_local lambda_runtime.h tests/get_latest_data_local.c)

add_executable(json json.h tests/json_tests.c)
target_compile_options(json PRIVATE
        -Werror=attribute-warning
        -Werror=format
        -Werror=incompatible-pointer-types
)

add_executable(get_latest_data get_latest_data.c)

find_package(CURL REQUIRED)
target_link_libraries(get_latest_data PRIVATE CURL::libcurl)
target_link_libraries(get_latest_data_local PRIVATE CURL::libcurl)

target_compile_options(get_latest_data PRIVATE
        -Werror=attribute-warning
        -Werror=format
        -Werror=incompatible-pointer-types
)

function(package_lambda target)
    set(package_dir "${CMAKE_BINARY_DIR}/packages/${target}")

    add_custom_command(
            TARGET ${target}
            POST_BUILD

            COMMAND ${CMAKE_COMMAND} -E make_directory "${package_dir}"
            COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${target}>" "${package_dir}/bootstrap"
            COMMAND chmod +x "${package_dir}/bootstrap"
            COMMAND zip -j -9 "${CMAKE_BINARY_DIR}/${target}.zip" "${package_dir}/bootstrap"

            COMMENT "Packaging Lambda ${target}"
    )
endfunction()

package_lambda(get_latest_data)