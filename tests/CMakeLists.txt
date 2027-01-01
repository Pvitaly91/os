add_executable(fs_checks checks.cpp)
set(programs manager editor shell settings desktop)
foreach(program IN LISTS programs)
  set(source "../src/apps/${program}.cpp")
  set_source_files_properties("${source}" PROPERTIES COMPILE_DEFINITIONS "app_main=${program}_main")
  target_sources(fs_checks PRIVATE "${source}")
endforeach()
target_sources(fs_checks PRIVATE modules.cpp conio.cpp ../src/libs/conio.c ../src/graphics/raster.c ../src/graphics/console.c ../src/apps/taskbar.cpp ../src/core/session.cpp)
target_sources(fs_checks PRIVATE widgets.cpp graphics.cpp context_menu.cpp ../src/libs/tui.c ../src/libs/gdi.c ../src/libs/gdi_backend.c ../src/libs/gui.cpp ../src/libs/gui_backend.cpp)
add_executable(exfat_check exfat_check.cpp)
add_executable(block_cache_checks block_cache.cpp)
target_link_libraries(block_cache_checks PRIVATE os_fs)
add_test(NAME shared_block_cache COMMAND block_cache_checks)
add_executable(storage_gate_checks storage_gate.cpp)
target_include_directories(storage_gate_checks PRIVATE ../src)
add_test(NAME storage_domains COMMAND storage_gate_checks)
add_executable(memory_checks memory.cpp ../src/core/memory.cpp)
target_include_directories(memory_checks PRIVATE ../src)
add_test(NAME physical_memory COMMAND memory_checks)
add_executable(interrupt_checks interrupts.cpp)
target_include_directories(interrupt_checks PRIVATE ../src ../platform)
add_test(NAME interrupt_manager COMMAND interrupt_checks)
add_executable(task_checks tasks.cpp ../src/core/memory.cpp)
target_include_directories(task_checks PRIVATE ../src)
add_test(NAME task_manager COMMAND task_checks)
add_executable(ipc_checks ipc.cpp)
target_include_directories(ipc_checks PRIVATE ../src)
add_test(NAME ipc_manager COMMAND ipc_checks)
add_executable(shared_checks shared.cpp ../src/core/memory.cpp)
target_include_directories(shared_checks PRIVATE ../src)
add_test(NAME shared_memory_manager COMMAND shared_checks)
add_executable(sync_checks sync.cpp)
target_include_directories(sync_checks PRIVATE ../src)
add_test(NAME synchronization_manager COMMAND sync_checks)
add_executable(application_checks applications.cpp)
target_include_directories(application_checks PRIVATE ../src)
add_test(NAME application_manager COMMAND application_checks)
add_executable(uifx_checks uifx.cpp ../src/libs/uifx.c)
target_include_directories(uifx_checks PRIVATE ../src)
add_test(NAME uifx_assets_and_abi COMMAND uifx_checks)
add_executable(window_checks windows.cpp)
target_include_directories(window_checks PRIVATE ../src)
add_test(NAME window_manager COMMAND window_checks)
target_link_libraries(fs_checks PRIVATE os_fs host_image)
if(MSVC)
  target_compile_options(fs_checks PRIVATE /EHsc)
  target_compile_options(exfat_check PRIVATE /EHsc)
  target_compile_options(memory_checks PRIVATE /EHsc)
  target_compile_options(interrupt_checks PRIVATE /EHsc)
endif()
add_test(NAME paths_and_block_io COMMAND fs_checks unit)
add_executable(partition_checks partition.cpp)
target_link_libraries(partition_checks PRIVATE os_fs)
add_test(NAME partition_manager COMMAND partition_checks)
add_test(NAME ide_deadline COMMAND fs_checks deadline)
add_test(NAME dos_conio COMMAND fs_checks conio)
add_test(NAME tui_widgets COMMAND fs_checks tui)
add_test(NAME module_format_and_utf8 COMMAND fs_checks modules)
add_test(NAME framebuffer_and_layout COMMAND fs_checks display)
add_test(NAME context_menu_api COMMAND fs_checks context-menu)
add_test(NAME gui_drag_and_resize COMMAND fs_checks gui)
add_test(NAME drive_browser COMMAND fs_checks browser)
add_test(NAME text_desktop COMMAND fs_checks desktop)
add_test(NAME modular_session COMMAND ${CMAKE_COMMAND}
    -DMODE=pair -DSESSION=ON -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/run.cmake)
add_test(NAME replace_sync_failure COMMAND ${CMAKE_COMMAND}
    -DMODE=pair -DFAULT=ON -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/run.cmake)
add_test(NAME document_versions COMMAND ${CMAKE_COMMAND}
    -DMODE=pair -DVERSIONS=ON -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/run.cmake)
add_test(NAME concurrent_metadata_journal COMMAND ${CMAKE_COMMAND}
    -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/multi-journal.cmake)
add_test(NAME document_crash_recovery COMMAND ${CMAKE_COMMAND}
    -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/crash.cmake)
foreach(mode pair legacy)
  add_test(NAME ${mode}_persistence COMMAND ${CMAKE_COMMAND}
    -DMODE=${mode} -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -DRAW=$<TARGET_FILE:exfat_check>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/run.cmake)
endforeach()




add_executable(api_contract_checks api_contract.cpp)
target_include_directories(api_contract_checks PRIVATE ../src)
add_test(NAME stable_api_contract COMMAND api_contract_checks)
add_executable(clipboard_checks clipboard.cpp ../src/fs/path.cpp)
target_include_directories(clipboard_checks PRIVATE ../src)
add_test(NAME clipboard_transactions COMMAND clipboard_checks)
add_test(NAME file_operations_transactions COMMAND ${CMAKE_COMMAND}
    -DMODE=pair -DFILEOPS=ON -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/run.cmake)
add_test(NAME file_operations_crash_recovery COMMAND ${CMAKE_COMMAND}
    -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/fileops-crash.cmake)

add_test(NAME filesystem_case_preservation COMMAND ${CMAKE_COMMAND}
    -DMODE=pair -DCASE_NAMES=ON -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/run.cmake)
add_executable(files_preview_checks files_preview.cpp)
target_include_directories(files_preview_checks PRIVATE ../src ../platform)
add_test(NAME files_preview_paint COMMAND files_preview_checks)
add_executable(preview_checks preview.cpp ../src/fs/path.cpp)
target_include_directories(preview_checks PRIVATE ../src ../platform)
add_test(NAME preview_protocol COMMAND preview_checks)
add_executable(format_checks formats.cpp)
target_include_directories(format_checks PRIVATE ../src ../platform)
add_test(NAME shared_format_api COMMAND format_checks
    "${CMAKE_SOURCE_DIR}/assets/demo-photos/Lake.bmp"
    "${CMAKE_SOURCE_DIR}/assets/demo-photos/Mountain-lake.png"
    "${CMAKE_SOURCE_DIR}/assets/demo-photos/Wildflowers.jpg")
add_executable(photo_checks photo.cpp)
target_include_directories(photo_checks PRIVATE ../src ../platform)
add_test(NAME portable_photo_decoders COMMAND photo_checks
    "${CMAKE_SOURCE_DIR}/assets/demo-photos/Lake.bmp"
    "${CMAKE_SOURCE_DIR}/assets/demo-photos/Mountain-lake.png"
    "${CMAKE_SOURCE_DIR}/assets/demo-photos/Wildflowers.jpg")
add_executable(properties_checks properties.cpp ../src/fs/path.cpp)
target_include_directories(properties_checks PRIVATE ../src)
add_test(NAME file_properties_metadata COMMAND properties_checks)
add_executable(search_checks search.cpp ../src/fs/path.cpp)
target_include_directories(search_checks PRIVATE ../src)
add_test(NAME file_search_streaming COMMAND search_checks)
add_executable(registry_checks registry.cpp ../src/fs/path.cpp)
target_include_directories(registry_checks PRIVATE ../src)
add_test(NAME application_registry COMMAND registry_checks)

add_executable(device_checks devices.cpp)
target_include_directories(device_checks PRIVATE ../src)
add_test(NAME device_inventory COMMAND device_checks)

add_executable(driver_checks drivers.cpp)
target_include_directories(driver_checks PRIVATE ../src)
add_test(NAME driver_manager COMMAND driver_checks)
add_executable(pnp_checks pnp.cpp)
target_include_directories(pnp_checks PRIVATE ../src)
add_test(NAME plug_and_play COMMAND pnp_checks)
add_executable(resource_checks resources.cpp)
target_include_directories(resource_checks PRIVATE ../src)
add_test(NAME hardware_resource_manager COMMAND resource_checks)
add_executable(launcher_grid_checks launcher_grid.cpp)
target_include_directories(launcher_grid_checks PRIVATE ../src)
add_test(NAME application_launcher_grid COMMAND launcher_grid_checks)

add_executable(usb_checks usb.cpp)
target_include_directories(usb_checks PRIVATE ../src)
add_test(NAME usb_controller_api COMMAND usb_checks)

add_executable(acpi_checks acpi.cpp)
target_include_directories(acpi_checks PRIVATE ../src)
add_test(NAME acpi_power_manager COMMAND acpi_checks)

add_executable(hal_checks hal.cpp ../src/core/hal.cpp ../src/core/kernel_boot.cpp)
target_include_directories(hal_checks PRIVATE ../src)
add_test(NAME hardware_abstraction_layer COMMAND hal_checks)

add_executable(uefi_boot_checks uefi_boot.cpp ../src/core/memory.cpp)
target_include_directories(uefi_boot_checks PRIVATE ../src)
add_test(NAME uefi_boot_handoff COMMAND uefi_boot_checks)
add_executable(sector_wal_checks sector_wal.cpp)
target_link_libraries(sector_wal_checks PRIVATE os_fs)
add_test(NAME sector_metadata_wal COMMAND sector_wal_checks)
add_test(NAME sector_wal_filesystem COMMAND ${CMAKE_COMMAND}
    -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/wal-pair.cmake)
add_executable(metadata_batch_checks metadata_batch.cpp)
target_link_libraries(metadata_batch_checks PRIVATE os_fs)
add_test(NAME metadata_batch_wal2 COMMAND metadata_batch_checks)
add_test(NAME metadata_batch_filesystem COMMAND ${CMAKE_COMMAND}
    -DPROFILE=pair-wal2 -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/wal-pair.cmake)
add_test(NAME metadata_batch_crash_recovery COMMAND ${CMAKE_COMMAND}
    -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/metadata-crash.cmake)
add_executable(metadata_lock_checks metadata_locks.cpp)
target_link_libraries(metadata_lock_checks PRIVATE os_fs)
add_test(NAME concurrent_metadata_locks COMMAND metadata_lock_checks)
add_executable(wal3_checks wal3.cpp)
target_link_libraries(wal3_checks PRIVATE os_fs)
add_test(NAME multi_transaction_wal3 COMMAND wal3_checks)
add_executable(block_io_checks block_io.cpp)
target_link_libraries(block_io_checks PRIVATE os_fs)
add_test(NAME asynchronous_block_io COMMAND block_io_checks)
add_test(NAME multi_transaction_filesystem COMMAND ${CMAKE_COMMAND}
    -DPROFILE=pair-wal3 -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/wal-pair.cmake)
add_test(NAME multi_transaction_crash_recovery COMMAND ${CMAKE_COMMAND}
    -DPROFILE=pair-wal3 -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/metadata-crash.cmake)
add_test(NAME mutation_publication_crash_recovery COMMAND ${CMAKE_COMMAND}
    -DMAKER=$<TARGET_FILE:mkimages> -DCHECK=$<TARGET_FILE:fs_checks>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/mutation-crash.cmake)
