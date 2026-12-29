# How many lines have [PASS] or [FAIL]. By the length of the text without them, because
# string(REGEX MATCHALL) returns a list with semicolons, and list(LENGTH) would count one more
# for every semicolon in a message.
cmake_minimum_required(VERSION 3.26)
function(osc_count_literal out_var text literal)
    string(LENGTH "${literal}" lit_len)
    string(LENGTH "${text}" full_len)
    string(REPLACE "${literal}" "" stripped "${text}")
    string(LENGTH "${stripped}" strip_len)
    if(lit_len EQUAL 0)
        set(${out_var} 0 PARENT_SCOPE)
        return()
    endif()
    math(EXPR n "(${full_len} - ${strip_len}) / ${lit_len}")
    set(${out_var} ${n} PARENT_SCOPE)
endfunction()
