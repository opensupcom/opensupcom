# Deletes the files of a folder that are not in the list any more, because CMake's copying only
# adds. Files that stay are not touched, or they would be copied again and signed again.
#   cmake -DSTAGE=<dir> -DKEEP=<a;b;c>  -P tools/prune_staged_bundle.cmake    what is in the list stays
#   cmake -DSTAGE=<dir> -DSOURCE=<dir>  -P tools/prune_staged_bundle.cmake    what the other folder has stays
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED STAGE OR NOT IS_DIRECTORY "${STAGE}")
    return()   # nothing staged yet; the copies will create it
endif()

if(DEFINED SOURCE)
    if(NOT IS_DIRECTORY "${SOURCE}")
        return()
    endif()
    file(GLOB_RECURSE KEEP RELATIVE "${SOURCE}" "${SOURCE}/*")
endif()

file(GLOB_RECURSE _present RELATIVE "${STAGE}" "${STAGE}/*")

foreach(_rel IN LISTS _present)
    list(FIND KEEP "${_rel}" _idx)
    if(_idx EQUAL -1)
        message(STATUS "bundle: pruning unlisted ${_rel}")
        file(REMOVE "${STAGE}/${_rel}")
    endif()
endforeach()
