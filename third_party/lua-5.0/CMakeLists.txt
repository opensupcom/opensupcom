# Lua 5.0.3 — patched with LuaPlus extensions for Supreme Commander compatibility
# Patches: != operator, continue statement, direct table iteration (for k,v in tbl do),
#          # line comments (retail FA lua uses them, e.g. /lua/system/repr.lua)

add_library(lua50 STATIC
    lapi.c
    lauxlib.c
    lbaselib.c
    lcode.c
    ldblib.c
    ldebug.c
    ldo.c
    ldump.c
    lfunc.c
    lgc.c
    liolib.c
    llex.c
    lmathlib.c
    lmem.c
    loadlib.c
    lobject.c
    lopcodes.c
    lparser.c
    lstate.c
    lstring.c
    lstrlib.c
    ltable.c
    ltablib.c
    ltm.c
    lundump.c
    lvm.c
    lzio.c
)

# Build as C
set_target_properties(lua50 PROPERTIES LINKER_LANGUAGE C)

# Public include directory so consumers can #include <lua.h>
target_include_directories(lua50 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# math.sin and its like are those of the simulation
target_link_libraries(lua50 PRIVATE osc_maths)

# Suppress common warnings in vendored code
if(MSVC)
    target_compile_options(lua50 PRIVATE /W0)
else()
    target_compile_options(lua50 PRIVATE -w)
endif()

# Stock Lua 5.0 takes the address of a member of a NULL object (lfunc.c), copies
# an uninitialised pointer it overwrites two lines later (lstate.c), and casts a
# double to int before checking that it fits (ltable.c). UBSan reports all of
# them in every run (#356). AddressSanitizer stays on for this library.
if(OSC_ENABLE_ASAN AND NOT MSVC)
    target_compile_options(lua50 PRIVATE
        -fno-sanitize=null,alignment,float-cast-overflow)
endif()
