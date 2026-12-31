cmake_minimum_required(VERSION 3.22)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()
project(MeridianEngine VERSION 0.5.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
find_package(Threads REQUIRED)

option(MERIDIAN_BUILD_LABS "Build repeatable performance experiments" ${PROJECT_IS_TOP_LEVEL})
option(MERIDIAN_STRICT "Treat warnings as errors in this project" OFF)
option(MERIDIAN_ROUTE_SIMD "Build optional vectorized route label scans" ON)

# The installed static libraries must not need the build machine's
# compiler PDB. CMake < 3.25 and older caches put /Zi directly in flags.
if(MSVC)
    foreach(flags IN ITEMS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELWITHDEBINFO)
        string(REPLACE "/Zi" "/Z7" ${flags} "${${flags}}")
    endforeach()
endif()

function(meridian_compile target)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_features(${target} PUBLIC cxx_std_20)
    if(MSVC)
        get_target_property(kind ${target} TYPE)
        if(kind STREQUAL "STATIC_LIBRARY" AND POLICY CMP0141)
            set_property(TARGET ${target} PROPERTY MSVC_DEBUG_INFORMATION_FORMAT
                "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
        endif()
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus
            $<$<BOOL:${MERIDIAN_STRICT}>:/WX>)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic
            $<$<BOOL:${MERIDIAN_STRICT}>:-Werror>)
    endif()
endfunction()

# Keep the development package usable with the CMake bundled by Ubuntu 22.04.
function(meridian_headers target)
    target_include_directories(${target} PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    target_sources(${target} PRIVATE ${ARGN})
    foreach(file IN LISTS ARGN)
        cmake_path(GET file PARENT_PATH folder)
        string(REGEX REPLACE "^include/" "" folder "${folder}")
        install(FILES "${file}" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/${folder}")
    endforeach()
endfunction()

add_library(meridian_core STATIC
    src/event_order.cpp
    src/calendar.cpp
    src/cadence.cpp
    src/membership.cpp
    src/entities.cpp
    src/road_network.cpp
    src/matching.cpp
    src/apportion.cpp
    src/accrual.cpp
    src/meters.cpp
    src/region_codec.cpp
    src/site_grid.cpp
    src/site_plan.cpp
    src/site_view.cpp
    src/executor.cpp
    src/runtime.cpp
    src/deadline.cpp
    src/routes.cpp
    src/region_routes.cpp
    src/directions.cpp
    src/route_chains.cpp
    src/shortcuts.cpp
    src/hub_scan.cpp
    src/overlay.cpp
    src/transit.cpp
    src/range_transit.cpp
    src/transit_partitions.cpp
    src/local_transit.cpp
    src/services.cpp
    src/ledger.cpp
    src/ledger_codec.cpp
    src/archive.cpp
    src/packing.cpp
    src/history.cpp
    src/journal.cpp
    src/command_log.cpp
    src/crc.cpp
    src/codec.cpp)
add_library(Meridian::Core ALIAS meridian_core)
meridian_compile(meridian_core)
if(MERIDIAN_ROUTE_SIMD)
    target_compile_definitions(meridian_core PRIVATE MERIDIAN_ROUTE_SIMD)
    if((MSVC AND MSVC_CXX_ARCHITECTURE_ID MATCHES "^([Xx]64|AMD64)$") OR
       (NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$" AND
        CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$"))
        target_sources(meridian_core PRIVATE src/hub_avx2.cpp)
        target_compile_definitions(meridian_core PRIVATE MERIDIAN_HUB_AVX2)
        if(MSVC)
            set_property(SOURCE src/hub_avx2.cpp APPEND PROPERTY COMPILE_OPTIONS /arch:AVX2)
        else()
            set_property(SOURCE src/hub_avx2.cpp APPEND PROPERTY COMPILE_OPTIONS -mavx2)
        endif()
    endif()
endif()
set_target_properties(meridian_core PROPERTIES EXPORT_NAME Core DEBUG_POSTFIX d)
target_link_libraries(meridian_core PRIVATE Threads::Threads)
meridian_headers(meridian_core
        include/meridian/event_order.hpp
        include/meridian/calendar.hpp
        include/meridian/cadence.hpp
        include/meridian/membership.hpp
        include/meridian/entities.hpp
        include/meridian/road_network.hpp
        include/meridian/matching.hpp
        include/meridian/apportion.hpp
        include/meridian/scheduled.hpp
        include/meridian/site_grid.hpp
        include/meridian/site_plan.hpp
        include/meridian/accrual.hpp
        include/meridian/meters.hpp
        include/meridian/executor.hpp
        include/meridian/runtime.hpp
        include/meridian/window_stream.hpp
        include/meridian/periodic_meters.hpp
        include/meridian/renewal_wheel.hpp
        include/meridian/deadline.hpp
        include/meridian/table.hpp
        include/meridian/cow_block.hpp
        include/meridian/block_store.hpp
        include/meridian/detail/paged_array.hpp
        include/meridian/paged_table.hpp
        include/meridian/publication.hpp
        include/meridian/time.hpp
        include/meridian/routes.hpp
        include/meridian/directions.hpp
        include/meridian/route_chains.hpp
        include/meridian/transit.hpp
        include/meridian/range_transit.hpp
        include/meridian/local_transit.hpp
        include/meridian/ledger.hpp
        include/meridian/archive.hpp
        include/meridian/history.hpp
        include/meridian/journal.hpp
        include/meridian/command_log.hpp
        include/meridian/access_codec.hpp
        include/meridian/loader.hpp
        include/meridian/codec.hpp)

add_library(meridian_planet STATIC src/planet.cpp src/grid_projection.cpp src/tiles.cpp src/stream.cpp
    src/lattice.cpp src/flood.cpp src/access.cpp src/access_flow.cpp src/corridor_graph.cpp
    src/surface_index.cpp src/surface_totals.cpp src/surface_layer.cpp src/morton.hpp)
add_library(Meridian::Planet ALIAS meridian_planet)
meridian_compile(meridian_planet)
set_target_properties(meridian_planet PROPERTIES EXPORT_NAME Planet DEBUG_POSTFIX d)
meridian_headers(meridian_planet include/meridian/planet.hpp include/meridian/tiles.hpp
        include/meridian/grid_projection.hpp
        include/meridian/lattice.hpp include/meridian/flood.hpp include/meridian/access.hpp
        include/meridian/access_flow.hpp include/meridian/corridor_graph.hpp
        include/meridian/stream.hpp include/meridian/surface_index.hpp
        include/meridian/surface_totals.hpp include/meridian/surface_layer.hpp)
target_link_libraries(meridian_planet PRIVATE Threads::Threads)

add_library(meridian_pixels STATIC src/pixels.cpp src/clusters.cpp src/mip_atlas.cpp)
add_library(Meridian::Pixels ALIAS meridian_pixels)
meridian_compile(meridian_pixels)
set_target_properties(meridian_pixels PROPERTIES EXPORT_NAME Pixels DEBUG_POSTFIX d)
meridian_headers(meridian_pixels include/meridian/pixels.hpp include/meridian/clusters.hpp
    include/meridian/mip_atlas.hpp)

set(meridian_exports meridian_core meridian_planet meridian_pixels)
option(MERIDIAN_D3D11 "Enable native D3D11 rendering on Windows" ${WIN32})
if(MERIDIAN_D3D11)
    if(NOT WIN32)
        message(FATAL_ERROR "D3D11 is only available on Windows")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS shaders/pixels.hlsl)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pixels.hlsl" MERIDIAN_SHADER)
    configure_file(cmake/shaders.hpp.in generated/meridian_shaders.hpp @ONLY)
    add_library(meridian_d3d11 STATIC src/d3d11.cpp)
    add_library(Meridian::D3D11 ALIAS meridian_d3d11)
    meridian_compile(meridian_d3d11)
    set_target_properties(meridian_d3d11 PROPERTIES EXPORT_NAME D3D11 DEBUG_POSTFIX d)
    meridian_headers(meridian_d3d11 include/meridian/d3d11.hpp)
    target_include_directories(meridian_d3d11 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(meridian_d3d11 PUBLIC Meridian::Planet Meridian::Pixels
        PRIVATE d3d11 dxgi d3dcompiler)
    list(APPEND meridian_exports meridian_d3d11)
endif()

function(meridian_test name component)
    add_executable(meridian_${name}_test tests/${name}.cpp)
    meridian_compile(meridian_${name}_test)
    target_link_libraries(meridian_${name}_test PRIVATE Meridian::${component})
    add_test(NAME ${component}.${name} COMMAND meridian_${name}_test)
    set_tests_properties(${component}.${name} PROPERTIES TIMEOUT 90)
endfunction()

if(BUILD_TESTING)
    meridian_test(event_order Core)
    meridian_test(sorting Core)
    meridian_test(foundation Core)
    meridian_test(runtime Core)
    meridian_test(periodic_stream Core)
    meridian_test(windows Core)
    meridian_test(renewal_windows Core)
    meridian_test(entities Core)
    meridian_test(road_network Core)
    set_tests_properties(Core.runtime Core.windows Core.entities PROPERTIES TIMEOUT 60)
    meridian_test(calendar Core)
    meridian_test(regions Core)
    meridian_test(paged_array Core)
    meridian_test(block_store Core)
    meridian_test(meters Core)
    meridian_test(matching Core)
    meridian_test(apportion Core)
    meridian_test(scheduled Core)
    meridian_test(site_grid Core)
    meridian_test(site_plan Core)
    meridian_test(site_view Core)
    meridian_test(routes Core)
    meridian_test(region_routes Core)
    meridian_test(route_chains Core)
    meridian_test(hubs Core)
    meridian_test(directions Core)
    meridian_test(hub_scan Core)
    meridian_test(transit Core)
    meridian_test(range_transit Core)
    # MSVC's checked iterators make the full-size reference algorithms
    # expensive in Debug. Preserve all cases and the Release timeouts.
    if(MSVC)
        set_tests_properties(Core.sorting Core.range_transit PROPERTIES
            TIMEOUT "$<IF:$<CONFIG:Debug>,300,90>")
    endif()
    meridian_test(transit_partitions Core)
    meridian_test(local_transit Core)
    meridian_test(sleeping Core)
    meridian_test(flow_reference Core)
    meridian_test(services Core)
    meridian_test(exchange Core)
    meridian_test(ledger Core)
    meridian_test(archive Core)
    meridian_test(packing Core)
    meridian_test(history Core)
    meridian_test(journal Core)
    meridian_test(command_log Core)
    meridian_test(loading Core)
    meridian_test(retirement Core)
    meridian_test(paged Core)
    meridian_test(cow_block Core)
    meridian_test(publication Core)
    meridian_test(planet Planet)
    meridian_test(grid_projection Planet)
    meridian_test(flood Planet)
    meridian_test(access Planet)
    meridian_test(access_flow Planet)
    meridian_test(access_codec Planet)
    target_link_libraries(meridian_access_codec_test PRIVATE Meridian::Core)
    meridian_test(corridor_graph Planet)
    meridian_test(surface Planet)
    meridian_test(spatial_queries Planet)
    meridian_test(surface_totals Planet)
    meridian_test(surface_layer Planet)
    meridian_test(tiles Planet)
    meridian_test(stream Planet)
    meridian_test(pixels Pixels)
    meridian_test(mip_atlas Pixels)
    meridian_test(clusters Pixels)
    if(MERIDIAN_D3D11)
        meridian_test(render D3D11)
        meridian_test(sprite_layer D3D11)
    endif()
endif()

function(meridian_lab name)
    add_executable(meridian_${name} labs/${name}.cpp)
    meridian_compile(meridian_${name})
    target_link_libraries(meridian_${name} PRIVATE Meridian::Core ${ARGN})
endfunction()

if(MERIDIAN_BUILD_LABS)
    # The application-specific cutoff scan is optional. Compile only its
    # isolated implementation for AVX2. Dispatch stays on the baseline ISA.
    option(MERIDIAN_LAB_AVX2 "Build the optional lab seat scan on x86-64" ON)
    function(meridian_seat_scan target)
        if(MERIDIAN_LAB_AVX2 AND ((MSVC AND MSVC_CXX_ARCHITECTURE_ID MATCHES "^([Xx]64|AMD64)$") OR
           (NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$" AND
            CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")))
            target_sources(${target} PRIVATE labs/seat_avx2.cpp)
            target_compile_definitions(${target} PRIVATE MERIDIAN_SEAT_AVX2)
            if(MSVC)
                set_property(SOURCE labs/seat_avx2.cpp PROPERTY COMPILE_OPTIONS /arch:AVX2)
            else()
                set_property(SOURCE labs/seat_avx2.cpp PROPERTY COMPILE_OPTIONS -mavx2)
            endif()
        endif()
    endfunction()
    if(BUILD_TESTING)
        foreach(check IN ITEMS live workshops settlements long_run phase allocation_audit visit_trial marks city_sites streets street_session)
            add_executable(meridian_${check}_test tests/${check}.cpp)
            meridian_compile(meridian_${check}_test)
            target_link_libraries(meridian_${check}_test PRIVATE Meridian::Core Meridian::Planet Meridian::Pixels)
            add_test(NAME Labs.${check} COMMAND meridian_${check}_test)
            set_tests_properties(Labs.${check} PROPERTIES TIMEOUT "$<IF:$<CONFIG:Debug>,600,180>")
        endforeach()
    endif()
    meridian_lab(scale)
    meridian_lab(entity_bench Meridian::Planet)
    meridian_lab(meters)
    meridian_lab(forecast)
    meridian_lab(work_orders)
    meridian_lab(reasons)
    meridian_lab(allocation)
    meridian_lab(competition)
    meridian_lab(decision_checks)
    meridian_seat_scan(meridian_competition)
    if(BUILD_TESTING)
        add_test(NAME Labs.decisions_corrupt COMMAND meridian_decision_checks)
        add_test(NAME Labs.competition_local COMMAND meridian_competition 4000 1 2 0)
        add_test(NAME Labs.competition_scattered COMMAND meridian_competition 400000 4 2 1)
        add_test(NAME Labs.competition_blocks COMMAND meridian_competition 40000 4 2 1 1 1)
        add_test(NAME Labs.competition_simd COMMAND meridian_competition 40000 4 2 1 1 2)
        add_test(NAME Labs.competition_wide COMMAND meridian_competition 40000 4 2 1 1 3)
        add_test(NAME Labs.competition_packed COMMAND meridian_competition 40000 4 2 1 1 4)
        add_test(NAME Labs.competition_separate COMMAND meridian_competition 40000 4 2 1 1 5)
        foreach(slice IN ITEMS 31 32 33 64 131072)
            add_test(NAME Labs.decisions_${slice} COMMAND meridian_competition 80000 4 4 1 ${slice} 5)
        endforeach()
        add_test(NAME Labs.decisions_local COMMAND meridian_competition 40000 3 4 0 77 6)
        foreach(slice IN ITEMS 1 31 32 33 77 127)
            add_test(NAME Labs.decisions_leaf_${slice} COMMAND meridian_competition 80000 4 4 1 ${slice} 8)
        endforeach()
        foreach(order IN ITEMS 7 8)
            add_test(NAME Labs.decisions_scattered_${order} COMMAND meridian_competition 160000 4 4 1 131072 ${order})
            add_test(NAME Labs.decisions_local_${order} COMMAND meridian_competition 40000 4 4 0 33 ${order})
            add_test(NAME Labs.decisions_reset_${order} COMMAND meridian_competition 80000 4 3 1 1 ${order} 2)
        endforeach()
        add_test(NAME Labs.competition_detached COMMAND meridian_competition 80000 4 3 1 1 6 2)
        add_test(NAME Labs.competition_recycle COMMAND meridian_competition 40000 4 3 1 1 5 2)
        add_test(NAME Labs.competition_recycle_local COMMAND meridian_competition 20000 3 3 0 1 4)
        set_tests_properties(Labs.competition_local Labs.competition_scattered Labs.competition_blocks
            Labs.competition_simd Labs.competition_wide Labs.competition_packed
            Labs.competition_separate Labs.competition_detached Labs.competition_recycle Labs.competition_recycle_local
            PROPERTIES TIMEOUT 90)
    endif()
    meridian_lab(choices)
    meridian_lab(barrier)
    meridian_lab(events)
    meridian_lab(calendar)
    meridian_lab(traffic)
    meridian_lab(ranges)
    meridian_lab(ferry)
    meridian_lab(supply)
    meridian_lab(regions Meridian::Planet Meridian::Pixels)
    meridian_lab(combined Meridian::Planet Meridian::Pixels)
    meridian_lab(temporal_probe Meridian::Planet Meridian::Pixels)
    meridian_lab(temporal_parts Meridian::Planet Meridian::Pixels)
    meridian_lab(replay Meridian::Planet Meridian::Pixels)
    set(meridian_replay_base "source-${PROJECT_VERSION}")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
        execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE meridian_head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(meridian_head MATCHES "^[0-9a-f]+$")
            set(meridian_replay_base "${meridian_head}")
        endif()
    endif()
    target_compile_definitions(meridian_replay PRIVATE MERIDIAN_REPLAY_BASE="${meridian_replay_base}")
    meridian_lab(temporal_endpoints Meridian::Planet Meridian::Pixels)
    meridian_lab(temporal_lifetime Meridian::Planet Meridian::Pixels)
    target_compile_definitions(meridian_temporal_endpoints PRIVATE MERIDIAN_REPLAY_BASE="${meridian_replay_base}")
    meridian_lab(production Meridian::Planet Meridian::Pixels)
    meridian_lab(revisit Meridian::Planet Meridian::Pixels)
    meridian_lab(capital_case Meridian::Planet Meridian::Pixels)
    meridian_lab(settlements Meridian::Planet Meridian::Pixels)
    meridian_lab(journal Meridian::Planet Meridian::Pixels)
    meridian_lab(recording Meridian::Planet)
    meridian_lab(interchange Meridian::Planet Meridian::Pixels)
    meridian_lab(session Meridian::Planet Meridian::Pixels)
    meridian_lab(storage Meridian::Planet Meridian::Pixels)
    meridian_lab(background Meridian::Planet Meridian::Pixels)
    meridian_lab(capture Meridian::Planet Meridian::Pixels)
    meridian_lab(diversity)
    meridian_lab(zoom Meridian::Planet)
    meridian_lab(water Meridian::Planet)
    meridian_lab(layers Meridian::Planet)
    meridian_lab(visits Meridian::Planet)
    meridian_lab(corridors Meridian::Planet)
    meridian_lab(tides Meridian::Planet Meridian::Pixels)
    meridian_lab(world_routes Meridian::Planet Meridian::Pixels)
    meridian_lab(predict Meridian::Planet)
    meridian_lab(spatial Meridian::Planet)
    meridian_lab(blocks Meridian::Planet)
    meridian_lab(street_shift Meridian::Planet)
    meridian_lab(networks Meridian::Planet)
    meridian_lab(linked Meridian::Planet)
    meridian_lab(street_audit Meridian::Planet)
    if(BUILD_TESTING)
        add_test(NAME Labs.recording COMMAND meridian_recording 10243 2)
        set_tests_properties(Labs.recording PROPERTIES TIMEOUT 90 LABELS integration)
        add_test(NAME Labs.ranges COMMAND meridian_ranges 16448 11 112 1)
        add_test(NAME Labs.range_split COMMAND meridian_ranges 16448 11 112 1 4)
        add_test(NAME Labs.range_proof COMMAND meridian_ranges 16448 11 1 2 4)
        set_tests_properties(Labs.ranges Labs.range_split Labs.range_proof PROPERTIES TIMEOUT 90)
        add_test(NAME Labs.meters COMMAND meridian_meters 10001 3 50 0 10)
        add_test(NAME Labs.forecast COMMAND meridian_forecast 10001 2 4 3 13)
        add_test(NAME Labs.layers COMMAND meridian_layers 8192 24 32)
        add_test(NAME Labs.blocks COMMAND meridian_blocks 96 36 7)
        add_test(NAME Labs.street_audit COMMAND meridian_street_audit 1000)
        set_tests_properties(Labs.street_audit PROPERTIES TIMEOUT "$<IF:$<CONFIG:Debug>,600,180>")
        add_test(NAME Labs.visits COMMAND meridian_visits 64 2500 100 2 1)
        add_test(NAME Labs.visit_prep COMMAND meridian_visits 64 2500 100 2 0 20)
        set_tests_properties(Labs.meters Labs.forecast Labs.visits Labs.visit_prep PROPERTIES TIMEOUT 90)
        # Single-config Ninja runs ctest without -C. A CONFIGURATIONS
        # filter would silently drop the integration tests from a Release build.
        if(CMAKE_CONFIGURATION_TYPES OR CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
            set(optimized)
            if(CMAKE_CONFIGURATION_TYPES)
                set(optimized CONFIGURATIONS Release RelWithDebInfo MinSizeRel)
            endif()
            foreach(experiment IN ITEMS work_orders choices ferry reasons)
                add_test(NAME Labs.${experiment} COMMAND meridian_${experiment} ${optimized})
                set_tests_properties(Labs.${experiment} PROPERTIES TIMEOUT 180 LABELS integration)
            endforeach()
            add_executable(meridian_capital_test tests/capital.cpp)
            meridian_compile(meridian_capital_test)
            target_link_libraries(meridian_capital_test PRIVATE Meridian::Core Meridian::Planet Meridian::Pixels)
            add_test(NAME Labs.capital COMMAND meridian_capital_test ${optimized})
            add_test(NAME Labs.replay COMMAND meridian_replay 100000 4 1 2 260 ${optimized})
            add_test(NAME Labs.replay_restart COMMAND ${CMAKE_COMMAND}
                -DREPLAY=$<TARGET_FILE:meridian_replay> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_restart.cmake ${optimized})
            add_test(NAME Labs.runtime_restart COMMAND ${CMAKE_COMMAND}
                -DREPLAY=$<TARGET_FILE:meridian_replay> -DRESTART_MODE=--runtime
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_restart.cmake ${optimized})
            add_test(NAME Labs.runtime_replay COMMAND meridian_replay 600000 4 1 2 260 8 37 2 --runtime-ss ${optimized})
            add_test(NAME Labs.temporal_endpoints COMMAND meridian_temporal_endpoints 515815 ${optimized})
            add_test(NAME Labs.temporal_lifetime COMMAND meridian_temporal_lifetime 8 ${optimized})
            add_test(NAME Labs.temporal_negative COMMAND ${CMAKE_COMMAND}
                -DREPLAY=$<TARGET_FILE:meridian_replay> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/temporal_negative.cmake ${optimized})
            add_test(NAME Labs.temporal_restart COMMAND ${CMAKE_COMMAND}
                -DREPLAY=$<TARGET_FILE:meridian_replay> -DRESTART_MODE=--runtime -DWINDOW_TRIAL=1
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_restart.cmake ${optimized})
            set_tests_properties(Labs.temporal_endpoints Labs.temporal_negative Labs.temporal_restart
                PROPERTIES TIMEOUT 360 LABELS integration)
            set_tests_properties(Labs.replay Labs.replay_restart Labs.runtime_restart Labs.runtime_replay
                PROPERTIES TIMEOUT 180 LABELS integration)
            add_test(NAME Labs.revisit COMMAND meridian_revisit 600000 0 2 1 2 1 6000 6100 11999 ${optimized})
            set_tests_properties(Labs.revisit PROPERTIES TIMEOUT 240 LABELS integration)
            add_test(NAME Labs.networks COMMAND meridian_networks 4 1600 4 900 1 ${optimized})
            add_test(NAME Labs.linked COMMAND meridian_linked 4 2048 7 4 1 ${optimized})
            set_tests_properties(Labs.linked PROPERTIES TIMEOUT 180 LABELS integration)
            set_tests_properties(Labs.networks PROPERTIES TIMEOUT 180 LABELS integration)
            set_tests_properties(Labs.capital PROPERTIES TIMEOUT 240 LABELS integration)
        endif()
    endif()
    if(MERIDIAN_D3D11)
        meridian_lab(lookup Meridian::D3D11)
        if(BUILD_TESTING)
            meridian_test(text_board D3D11)
            add_test(NAME Labs.lookup COMMAND meridian_lookup 384 2 1)
            set_tests_properties(Labs.lookup PROPERTIES TIMEOUT 90)
        endif()
        # The graphical lab programs share a runtime directory. Copy once, even
        # when only the atlas changed or several targets build concurrently.
        add_custom_target(meridian_atlas
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:meridian_viewer>"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/labs/fixtures/coast.atlas"
                "$<TARGET_FILE_DIR:meridian_viewer>/coast.atlas"
            DEPENDS labs/fixtures/coast.atlas VERBATIM)
        foreach(lab IN ITEMS gpu viewer observe film levels metropolis street_live retained)
            meridian_lab(${lab} Meridian::D3D11)
            add_dependencies(meridian_${lab} meridian_atlas)
        endforeach()
        meridian_seat_scan(meridian_observe)
        if(BUILD_TESTING)
            add_test(NAME Labs.retained COMMAND meridian_retained 640 0 1)
            set_tests_properties(Labs.retained PROPERTIES TIMEOUT 180 LABELS integration)
        endif()
        set_target_properties(meridian_viewer PROPERTIES WIN32_EXECUTABLE TRUE)
        target_compile_definitions(meridian_viewer PRIVATE UNICODE _UNICODE)
        # The viewer instantiates every lab panel. MSVC's checked iterator
        # specializations can exceed the 65,279 COFF section limit.
        target_compile_options(meridian_viewer PRIVATE
            "$<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Debug>>:/bigobj>")
        if(MSVC)
            enable_language(RC)
            configure_file(cmake/viewer.rc.in generated/viewer.rc @ONLY)
            target_sources(meridian_viewer PRIVATE labs/viewer.manifest
                "${CMAKE_CURRENT_BINARY_DIR}/generated/viewer.rc")
        endif()
    endif()
endif()

set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/MeridianEngine")
install(TARGETS ${meridian_exports} EXPORT MeridianTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(EXPORT MeridianTargets NAMESPACE Meridian::
    FILE MeridianTargets.cmake DESTINATION "${package_dir}")
set(meridian_export_components)
foreach(meridian_export IN LISTS meridian_exports)
    get_target_property(meridian_component ${meridian_export} EXPORT_NAME)
    list(APPEND meridian_export_components "${meridian_component}")
endforeach()
configure_package_config_file(cmake/MeridianEngineConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/MeridianEngineConfig.cmake"
    INSTALL_DESTINATION "${package_dir}")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/MeridianEngineConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}" COMPATIBILITY ExactVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/MeridianEngineConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/MeridianEngineConfigVersion.cmake"
    DESTINATION "${package_dir}")
