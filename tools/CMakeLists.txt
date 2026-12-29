foreach(tool itchgen itchreplay itchbench)
  add_executable(${tool} ${tool}.cpp)
  target_link_libraries(${tool} PRIVATE itchbook::itchbook itchbook_options)
endforeach()
