set(managed_haystack_dir "${CMAKE_BINARY_DIR}/dotnet/managed-haystack")
add_custom_target(vmf_managed_haystack ALL
    COMMAND "${VMF_DOTNET_EXECUTABLE}" build "${CMAKE_CURRENT_SOURCE_DIR}/ManagedHaystack.csproj"
        --artifacts-path "${CMAKE_BINARY_DIR}/dotnet/managed-haystack-artifacts"
        --output "${managed_haystack_dir}/original"
        "-p:CoverageRuntime=${VMF_BUILD_OUTPUT_DIR}/dotnet/Vmf.ManagedCoverage.dll"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${managed_haystack_dir}/original" "${managed_haystack_dir}/staged"
    COMMAND "${VMF_DOTNET_EXECUTABLE}" "${VMF_BUILD_OUTPUT_DIR}/dotnet/Instrumenter.dll"
        "${managed_haystack_dir}/staged/ManagedHaystack.dll"
    VERBATIM)
add_dependencies(vmf_managed_haystack vmf_dotnet_instrumenter)
add_dependencies(vader vmf_managed_haystack)

configure_file(haystack_stdin.yaml "${managed_haystack_dir}/haystack_stdin.yaml" COPYONLY)
configure_file(haystack_stdin_reuse.yaml "${managed_haystack_dir}/haystack_stdin_reuse.yaml" COPYONLY)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/haystack_stdin_reuse.yaml" managed_haystack_shmem_config)
    string(REPLACE "haystack_stdin_reuse.yaml" "haystack_shmem.yaml"
        managed_haystack_shmem_config "${managed_haystack_shmem_config}")
    string(REPLACE "managed-haystack-reuse-output" "managed-haystack-shmem-output"
        managed_haystack_shmem_config "${managed_haystack_shmem_config}")
    string(REPLACE "  reuseProcess: true" "  reuseProcess: true\n  inputMode: shmem"
        managed_haystack_shmem_config "${managed_haystack_shmem_config}")
    file(GENERATE OUTPUT "${managed_haystack_dir}/haystack_shmem.yaml"
        CONTENT "${managed_haystack_shmem_config}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS haystack_stdin_reuse.yaml)
endif()
file(COPY test-input DESTINATION "${managed_haystack_dir}")
