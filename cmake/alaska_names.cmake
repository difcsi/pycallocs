# Which names Alaska's allocator goes by: halloc/hcalloc/hrealloc/hfree, or (on
# its dev line) alaska_halloc/.../alaska_hfree. The first of the alaska.h given
# that exists decides, by whether it declares alaska_halloc (a mention in a
# comment does not count); a change to it reconfigures. <out> is set to TRUE for
# the alaska_ names. Shared by the top-level build and vmextensions/lua.
function(alaska_prefixed_names out)
    set(_prefixed FALSE)
    foreach(h ${ARGN})
        if(EXISTS "${h}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${h}")
            file(STRINGS "${h}" _decl REGEX "^[ \t]*(extern[ \t]+)?[A-Za-z_][A-Za-z_0-9 ]*\\*[ \t]*alaska_halloc[ \t]*\\(")
            if(_decl)
                set(_prefixed TRUE)
            endif()
            set(${out} ${_prefixed} PARENT_SCOPE)
            return()
        endif()
    endforeach()
    string(REPLACE ";" ", " _looked "${ARGN}")
    message(WARNING "alaska: no alaska.h to tell its allocator's names (looked for ${_looked}); "
                    "assuming halloc/hcalloc/hrealloc/hfree. If this Alaska has only "
                    "alaska_halloc/.../alaska_hfree, the fixtures and the extension will not load: "
                    "build Alaska first, or point ALASKA_OPT_DIR/ALASKA_OPT_TREE at its install.")
    set(${out} ${_prefixed} PARENT_SCOPE)
endfunction()
