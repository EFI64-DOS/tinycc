cmake_minimum_required(VERSION 3.22)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(edos-tcc LANGUAGES C)
    if(CMAKE_CROSSCOMPILING)
        find_package(efi64dos CONFIG REQUIRED)
    endif()
    include(../system/cmake/Dependencies.cmake)
endif()
prepare_source(TinyCC Tiny-C-Compiler/tinycc-mirror-repository ec246b34fea6d0ff5851f954194a9cfa392067ce libtcc.c)
set(port "${CMAKE_CURRENT_BINARY_DIR}/tcc-src")
file(GLOB sources upstream/*.h upstream/*.c upstream/*.def)
foreach(src IN LISTS sources)
    get_filename_component(name "${src}" NAME)
    configure_file("${src}" "${port}/${name}" COPYONLY)
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS edos.patch)
execute_process(COMMAND patch -s -p1 -i "${CMAKE_CURRENT_SOURCE_DIR}/edos.patch"
                WORKING_DIRECTORY "${port}" COMMAND_ERROR_IS_FATAL ANY)

find_program(PYTHON python3 REQUIRED NO_CMAKE_FIND_ROOT_PATH)
find_program(HOST_CC cc REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(llvm /opt/homebrew/opt/llvm/bin)
if(TARGET efi64dos_musl)
    set(sdk "${CMAKE_BINARY_DIR}/musl-libc/edos/include")
    set(syscalls "${CMAKE_CURRENT_SOURCE_DIR}/../musl-libc/runtime/syscalls.c")
    set(runtime "$<TARGET_FILE:efi64dos_musl>")
else()
    set(EFI64DOS_SDK_ROOT /usr/local/efi64dos-sdk CACHE PATH "Installed musl SDK")
    set(sdk "${EFI64DOS_SDK_ROOT}/include")
    set(syscalls "${EFI64DOS_SDK_ROOT}/share/efi64dos/syscalls.c")
    set(runtime "${EFI64DOS_SDK_ROOT}/lib/libefi64dos_musl.a")
endif()
file(GLOB_RECURSE headers CONFIGURE_DEPENDS include/*.h upstream/include/*.h "${sdk}/*.h")
set(bundle_deps "${syscalls}" "${runtime}")
add_custom_command(OUTPUT "${port}/bundle.inc"
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/src/bundle.py" "${port}"
        "${runtime}" "${syscalls}" "${sdk}" "${llvm}"
    DEPENDS src/bundle.py src/setjmp.S ${bundle_deps} ${headers} VERBATIM)
set(host "${CMAKE_CURRENT_BINARY_DIR}/edos-tcc")
set(includes "-I${CMAKE_CURRENT_SOURCE_DIR}/src" "-I${port}" "-I${CMAKE_CURRENT_SOURCE_DIR}/../shared/include")
set(driver "${CMAKE_CURRENT_SOURCE_DIR}/src/driver.c")
file(GLOB driver_files CONFIGURE_DEPENDS src/*.c src/*.h)
set(deps ${driver_files} ${sources} edos.patch "${port}/bundle.inc" ../shared/include/edos.h)
add_custom_command(OUTPUT "${host}"
    COMMAND "${HOST_CC}" -O2 ${includes} "${driver}" -o "${host}"
    DEPENDS ${deps} VERBATIM)
add_custom_target(host-tcc ALL DEPENDS "${host}")

if(TARGET EFI64DOS::runtime)
    set(guest "${CMAKE_BINARY_DIR}/TCC.EXE")
    add_custom_command(OUTPUT "${guest}"
        COMMAND "${llvm}/clang" --target=x86_64-unknown-windows -O2 -ffreestanding
            -fno-stack-protector -mno-stack-arg-probe -mno-red-zone -U_WIN32 -U_WIN64
            -nostdlibinc -DEDOS_GUEST=1
            ${includes} "-I${sdk}"
            -c "${driver}" -o driver.obj
        COMMAND "${host}" --stack 1048576 driver.obj -o "${guest}"
        DEPENDS ${deps} "${host}" VERBATIM)
    if(BUILD_BUNDLED_APPS OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        set(guest_default ALL)
    endif()
    add_custom_target(tcc-guest ${guest_default} DEPENDS "${guest}")
    # Makefile generators otherwise schedule the same host build twice under -j.
    add_dependencies(tcc-guest host-tcc)
elseif(NOT TARGET EFI64DOS::runtime)
    include(CTest)
    if(BUILD_TESTING)
        add_test(NAME edos-format COMMAND "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/check.py" "${host}")
    endif()
endif()
