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
set(libc "${CMAKE_CURRENT_SOURCE_DIR}/../newlib/upstream/newlib/libc")
set(sdk "${CMAKE_CURRENT_SOURCE_DIR}/../newlib/include")
set(syscalls "${libc}/sys/efi64dos/syscalls.c")
set(runtime source)
if(TARGET EFI64DOS::runtime)
    set(runtime "$<TARGET_FILE:EFI64DOS::runtime>")
    if(efi64dos_NEWLIB_INCLUDE)
        get_filename_component(NEWLIB_DIR "${efi64dos_NEWLIB_INCLUDE}" DIRECTORY)
        set(syscalls "${efi64dos_SYSCALLS}")
        get_target_property(sdk EFI64DOS::runtime INTERFACE_INCLUDE_DIRECTORIES)
        list(GET sdk 0 sdk)
    endif()
else()
    set(NEWLIB_DIR /usr/local/efi64dos-newlib/x86_64-elf CACHE PATH "Target Newlib")
    if(NOT EXISTS "${syscalls}")
        set(EFI64DOS_NEWLIB_SOURCE_ONLY ON)
        add_subdirectory(../newlib "${CMAKE_CURRENT_BINARY_DIR}/newlib" EXCLUDE_FROM_ALL)
    endif()
endif()
file(GLOB_RECURSE headers CONFIGURE_DEPENDS include/*.h upstream/include/*.h
    "${NEWLIB_DIR}/include/*.h" "${sdk}/*.h")
set(bundle_deps "${syscalls}" "${NEWLIB_DIR}/lib/libc.a" "${NEWLIB_DIR}/lib/libm.a")
if(runtime STREQUAL "source")
    list(APPEND bundle_deps "${CMAKE_CURRENT_SOURCE_DIR}/../newlib/src/sigaction.c" "${libc}/sys/efi64dos/crt0.S" "${libc}/sys/efi64dos/fcntl.S" "${libc}/sys/efi64dos/framebuffer.c"
        "${libc}/string/memcpy.c" "${libc}/string/memset.c" "${libc}/stdio/vfprintf.c")
else()
    list(APPEND bundle_deps "${runtime}")
endif()
add_custom_command(OUTPUT "${port}/bundle.inc"
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/src/bundle.py" "${port}"
        "${NEWLIB_DIR}" "${runtime}" "${syscalls}" "${sdk}" "${llvm}"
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
            -D__wchar_t=__newlib_wchar_t -DEDOS_GUEST=1 -D_POSIX_TIMERS=200809L
            -D_POSIX_MONOTONIC_CLOCK=200809L ${includes} "-I${NEWLIB_DIR}/include"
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
