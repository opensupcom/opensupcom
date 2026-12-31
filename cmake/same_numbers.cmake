# -- The same numbers on every computer --
# In a network match all computers work out the same match and only send orders, so a sum must
# have the same result everywhere. A compiler may turn a * b + c into one operation, which
# rounds once and not twice, and whether it does depends on the compiler and the processor. So
# this is switched off, and -ffast-math and /fp:fast must not be used either.
# It is for everything, also for the Lua and the renderer, because floats of the match are
# worked out in nearly every library, and a file that moves should not change its flags. It does
# not reach the libraries of vcpkg, none of which works on the match. The tests same_maths and
# determinism_digest_pin check the result; docs/same-on-every-system.md has all the rules.
if(MSVC)
    # This is the default already. On ARM64 it may still join the two operations, which nobody
    # has checked; same_maths fails there if it does.
    add_compile_options(/fp:precise)
else()
    add_compile_options(-ffp-contract=off)
endif()
