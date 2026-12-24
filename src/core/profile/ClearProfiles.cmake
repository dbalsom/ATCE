# GCC would otherwise merge new counts with stale ones from an earlier build.
file(GLOB counters "profiles/marty_mc286/*.gcda" "profiles/atce_core/*.gcda")
if(counters)
    file(REMOVE ${counters})
endif()
