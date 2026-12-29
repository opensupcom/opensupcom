# What the scripts change on the ground while the game runs is drawn: the decals of a building,
# and the ground that it levels. An engineer builds it during the pictures (--capture-build),
# because only then is there a tarmac, and only then is the ground changed after it was first
# drawn.
#   records     the decals of the scripts: normalOnly + undrawable + drawable
#   drawable    noGeometry + textureMissing + stored
#   postScene   of these, the ones made after the scene; those of the map itself do not count
#   submitted   drawn in this frame
#   normalOnly  'Normals' and 'Alpha Normals', which have a pass and a line of their own
#   terrain_refresh  how often the ground has changed, and how many corners
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("runtime decal gate (${PROFILE})" "${FA_PATH}" "${INIT}")

# The ground slopes by an ogrid under the factory. The camera is fixed, with its field of view,
# so that every run has the same picture.
set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/runtime-decal-${PROFILE}")
file(REMOVE_RECURSE "${out_dir}")
file(MAKE_DIRECTORY "${out_dir}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --camera-x 597 --camera-z 24
            --camera-dist 28 --camera-yaw 0 --camera-pitch 1.5
            --camera-fov 0.785
            --no-fow
            --capture-build ueb0101
            --capture-frames 30,3000
            --capture-dir "${out_dir}"
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

file(WRITE "${out_dir}/run.log" "${all}")

# Without Vulkan it cannot be tested.
if(all MATCHES "windowing_extensions_not_present" OR
   all MATCHES "Failed to create Vulkan instance")
    message(STATUS
        "runtime decal gate (${PROFILE}): no Vulkan surface; set "
        "VK_ICD_FILENAMES (see AGENTS.md) — SKIPPED, not passed")
    cmake_language(EXIT 77)
endif()

if(NOT rc EQUAL 0)
    message(FATAL_ERROR
        "runtime decal gate FAILED on ${PROFILE}: engine exited ${rc}. "
        "Retained log ${out_dir}/run.log")
endif()

string(REGEX MATCHALL
    "\\[capture\\] runtime_decals records=[0-9]+ normalOnly=[0-9]+ undrawable=[0-9]+ drawable=[0-9]+ noGeometry=[0-9]+ textureMissing=[0-9]+ stored=[0-9]+ postScene=[0-9]+ submitted=[0-9]+ postSceneSubmitted=[0-9]+ rebuilds=[0-9]+"
    decal_lines "${all}")
string(REGEX MATCHALL
    "\\[capture\\] terrain_refresh events=[0-9]+ count=[0-9]+ vertices=[0-9]+"
    terrain_lines "${all}")

string(REGEX MATCHALL
    "\\[capture\\] runtime_normal_decals records=[0-9]+ stored=[0-9]+ submitted=[0-9]+"
    normal_lines "${all}")

foreach(line IN LISTS decal_lines normal_lines terrain_lines)
    message(STATUS "runtime decal gate (${PROFILE}): ${line}")
endforeach()

# Without these lines the test has not run.
list(LENGTH decal_lines decal_line_count)
list(LENGTH terrain_lines terrain_line_count)
list(LENGTH normal_lines normal_line_count)
if(NOT decal_line_count EQUAL 2 OR NOT terrain_line_count EQUAL 2 OR
   NOT normal_line_count EQUAL 2)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): expected one runtime_decals, one "
        "runtime_normal_decals and one terrain_refresh census per captured "
        "frame (2 each), got ${decal_line_count}, ${normal_line_count} and "
        "${terrain_line_count} — the run never reached both capture frames. "
        "Log ${out_dir}/run.log")
endif()

# The later picture has the building.
list(GET decal_lines 1 late_decals)
list(GET terrain_lines 1 late_terrain)
list(GET normal_lines 1 late_normals)

# With the blank in front, or "drawable=" would be found in "undrawable=".
macro(osc_field line name outvar)
    string(REGEX MATCH " ${name}=([0-9]+)" _m "${line}")
    if(NOT _m)
        message(FATAL_ERROR "runtime decal gate (${PROFILE}): no ${name} in "
                            "'${line}'")
    endif()
    set(${outvar} "${CMAKE_MATCH_1}")
endmacro()

osc_field("${late_decals}" "records"             d_records)
osc_field("${late_decals}" "normalOnly"          d_normal)
osc_field("${late_decals}" "undrawable"          d_undrawable)
osc_field("${late_decals}" "drawable"            d_drawable)
osc_field("${late_decals}" "noGeometry"          d_nogeom)
osc_field("${late_decals}" "textureMissing"      d_notex)
osc_field("${late_decals}" "stored"              d_stored)
osc_field("${late_decals}" "postScene"           d_post)
osc_field("${late_decals}" "submitted"           d_submitted)
osc_field("${late_decals}" "postSceneSubmitted"  d_post_submitted)
osc_field("${late_normals}" "records"            n_records)
osc_field("${late_normals}" "stored"             n_stored)
osc_field("${late_normals}" "submitted"          n_submitted)
osc_field("${late_terrain}" "events"             t_events)
osc_field("${late_terrain}" "count"              t_count)
osc_field("${late_terrain}" "vertices"           t_vertices)

# -- The numbers add up --
# None may get lost on the way.
math(EXPR record_sum "${d_normal} + ${d_undrawable} + ${d_drawable}")
if(NOT record_sum EQUAL d_records)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): records=${d_records} but "
        "normalOnly+undrawable+drawable=${record_sum} — a runtime decal left "
        "the census without being counted anywhere.")
endif()
math(EXPR drawable_sum "${d_nogeom} + ${d_notex} + ${d_stored}")
if(NOT drawable_sum EQUAL d_drawable)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): drawable=${d_drawable} but "
        "noGeometry+textureMissing+stored=${drawable_sum}.")
endif()

# -- The decals are drawn --
if(d_records LESS 1)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): the sim held NO runtime decal at "
        "all, so this run measured an empty population. That is a fixture "
        "failure, not a pass — check --capture-build actually built.")
endif()
if(d_post LESS 1)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): postScene=0 — nothing the sim made "
        "AFTER build_scene held geometry, so the structure's tarmac never "
        "existed and the map's own load-time splats are all this could have "
        "measured.")
endif()
if(d_notex GREATER 0)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): textureMissing=${d_notex} of "
        "${d_drawable} drawable — a runtime decal texture did not resolve "
        "through retail's /env/common/{decals,splats}/ rule.")
endif()
if(NOT d_submitted EQUAL d_stored)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): submitted=${d_submitted} of "
        "stored=${d_stored} — a held runtime decal was not drawn. At this "
        "camera every stored record is inside its LOD cutoff.")
endif()
if(NOT d_post_submitted EQUAL d_post)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): postSceneSubmitted="
        "${d_post_submitted} of postScene=${d_post} — the decals the running "
        "sim made were held and not drawn.")
endif()

# -- And those for the normals --
if(n_records LESS 1)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): no runtime normal decal — the "
        "factory's tarmac has one, so this run measured nothing.")
endif()
if(NOT n_stored EQUAL n_records OR NOT n_submitted EQUAL n_stored)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): of ${n_records} runtime normal "
        "decals ${n_stored} were held and ${n_submitted} drawn into the "
        "terrain normal target.")
endif()

# -- The ground has changed --
if(t_events LESS 1)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): the sim never wrote the heightmap "
        "after build_scene (events=0), so the flatten arm measured nothing. "
        "The subject must be built DURING the render loop.")
endif()
if(t_count LESS 1 OR t_vertices LESS 1)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): terrain_refresh events=${t_events} "
        "but count=${t_count} vertices=${t_vertices} — the sim flattened the "
        "ground and not one terrain vertex was pushed back to the GPU.")
endif()

# -- And there is a picture --
if(NOT EXISTS "${out_dir}/manifest.tsv")
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): the capture wrote no manifest.")
endif()
file(STRINGS "${out_dir}/manifest.tsv" manifest_rows)
list(LENGTH manifest_rows manifest_count)
if(manifest_count LESS 2)
    message(FATAL_ERROR
        "runtime decal gate (${PROFILE}): manifest has ${manifest_count} rows, "
        "expected 2 captured frames.")
endif()

message(STATUS
    "runtime decal gate (${PROFILE}): PASS — runtime decals "
    "${d_submitted}/${d_stored} submitted (${d_post_submitted}/${d_post} made "
    "after build_scene), normal decals ${n_submitted}/${n_records}, terrain "
    "refresh ${t_count}/${t_events} writes moved ${t_vertices} vertices; "
    "artifacts in ${out_dir}")
