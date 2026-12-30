# Translated functions compiled 80 to a unit (tools/tx_shard.py, PORT_TX_SHARD), included by CMakeLists.txt after native.cmake.
# gen_port writes tx_shards.cmake: PORT_TX_CHUNKS (the shards' numbers) and PORT_TX_CHUNK_NNN (the wrappers each #includes).
# A shard takes its wrappers' place in PORT_TX, as tx_shard/txchunk_NNN.c, while every one of them is still there as
# gen_port wrote it: a hook site (tools/lua_kit.py, hook_sites.py) names its own copy of a wrapper, and natc takes some out.
# Such a shard is left out and its wrappers compile one by one, so no function is ever built twice.
# tx_shards.txt goes beside port.map: tools/perf_map.py reads a shard's functions by it.
file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/tx_shards.txt")
if(PORT_TX AND PORT_TX_SHARD AND PORT_GAME_O2 AND NOT PORT_CHECKED AND NOT PORT_ASAN AND EXISTS "${PORT_GEN}/tx_shards.cmake")
  if(NOT CMAKE_SCRIPT_MODE_FILE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PORT_GEN}/tx_shards.cmake")
  endif()
  include("${PORT_GEN}/tx_shards.cmake")
  set(PORT_TX_UNITS "")
  set(PORT_TX_LOOSE 0)
  foreach(_n IN LISTS PORT_TX_CHUNKS)
    list(LENGTH PORT_TX _all)
    list(LENGTH PORT_TX_CHUNK_${_n} _own)
    set(_rest ${PORT_TX})
    list(REMOVE_ITEM _rest ${PORT_TX_CHUNK_${_n}})
    list(LENGTH _rest _left)
    math(EXPR _found "${_all} - ${_left}")
    if(_found EQUAL _own)
      set(PORT_TX ${_rest})
      list(APPEND PORT_TX_UNITS "${PORT_GEN}/tx_shard/txchunk_${_n}.c")
    else()
      math(EXPR PORT_TX_LOOSE "${PORT_TX_LOOSE} + 1")
    endif()
  endforeach()
  list(LENGTH PORT_TX_UNITS _units)
  list(LENGTH PORT_TX _single)
  message(STATUS "translator C: ${_units} units of up to 80 functions, ${_single} single, ${PORT_TX_LOOSE} units taken apart")
  list(PREPEND PORT_TX ${PORT_TX_UNITS})
  configure_file("${PORT_GEN}/tx_shards.txt" "${CMAKE_CURRENT_BINARY_DIR}/tx_shards.txt" COPYONLY)
endif()
