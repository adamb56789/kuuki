cmake_minimum_required(VERSION 3.28)
project(kuuki C)

set(CMAKE_C_STANDARD 11)

string(APPEND CMAKE_C_FLAGS_RELEASE " -march=x86-64-v3")

# Tests for header libraries
foreach (target ds json)
    add_executable(${target} tests/${target}_tests.c)
    target_compile_options(${target} PRIVATE
            -Werror=attribute-warning
            -Werror=format
            -Werror=incompatible-pointer-types
    )
endforeach ()

# Compile and package Lambdas

find_package(CURL REQUIRED)
find_package(LibLZMA REQUIRED)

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

foreach (lambda get_latest_data aggregate_data)
    add_executable(${lambda} ${lambda}.c)
    target_link_libraries(${lambda} PRIVATE CURL::libcurl PRIVATE LibLZMA::LibLZMA)
    target_compile_options(${lambda} PRIVATE
            -Werror=attribute-warning
            -Werror=format
            -Werror=incompatible-pointer-types
    )
    package_lambda(${lambda})

    add_executable(${lambda}_local local/${lambda}_local.c)
    target_link_libraries(${lambda}_local PRIVATE CURL::libcurl PRIVATE LibLZMA::LibLZMA)
    target_compile_options(${lambda}_local PRIVATE
            -Werror=attribute-warning
            -Werror=format
            -Werror=incompatible-pointer-types
    )
endforeach ()
