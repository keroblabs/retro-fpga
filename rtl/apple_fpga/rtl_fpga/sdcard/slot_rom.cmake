# The assembler must run on the build host, even in the RP2040 cross-build.
function(assemble_sdcard_slot output source_dir)
    find_program(SDCARD_HOST_CC NAMES cc gcc clang NO_CMAKE_FIND_ROOT_PATH)
    if(NOT SDCARD_HOST_CC)
        message(FATAL_ERROR "A native C compiler is required to assemble the SD slot ROM")
    endif()
    get_filename_component(repo "${source_dir}/../../../.." ABSOLUTE)
    set(xa "${repo}/emulators/apple_iie/xa_embedded")
    set(host_include "${repo}/host_common/system")
    set(host_adapter "${source_dir}/../apple_system/xa_host.c")
    foreach(file xa xaa xacharset xal xao xap xar xar2 xat xau)
        list(APPEND xa_sources "${xa}/${file}.c")
    endforeach()
    file(GLOB xa_headers CONFIGURE_DEPENDS "${xa}/*.h")
    set(assembler "${output}.xa-host")
    set(slot_source "${source_dir}/hdd_src_sdcard.asm")
    add_custom_command(OUTPUT "${assembler}"
        COMMAND "${SDCARD_HOST_CC}" -std=gnu11 -O2 "-I${xa}" "-I${host_include}"
            "${host_adapter}" ${xa_sources} -o "${assembler}"
        DEPENDS "${host_adapter}" "${host_include}/types.h" ${xa_sources} ${xa_headers}
        COMMENT "Build the host XA assembler for the SD slot ROM"
        VERBATIM)
    add_custom_command(OUTPUT "${output}"
        COMMAND "${assembler}" "${slot_source}" "${output}"
        DEPENDS "${assembler}" "${slot_source}"
        WORKING_DIRECTORY "${source_dir}"
        COMMENT "Assemble the FPGA SD boot and ProDOS driver ROM"
        VERBATIM)
endfunction()