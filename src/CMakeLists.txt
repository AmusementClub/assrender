set(PluginName "assrender")

if (NOT WIN32)
  string(TOLOWER "${PluginName}" PluginName)
endif()

set(ProjectName "${PluginName}")
project(${ProjectName} LANGUAGES C)

file(GLOB ASSRender_SRC *.c)

if(WIN32)
    list(APPEND ASSRender_SRC "ASSRender.rc")
    if(NOT MINGW)
      list(APPEND ASSRender_SRC "assrender.def")
    endif()
endif()

add_library(${PluginName} SHARED ${ASSRender_SRC})

set_target_properties(${PluginName} PROPERTIES "OUTPUT_NAME" "${PluginName}")
if (MINGW)
  set_target_properties(${PluginName} PROPERTIES PREFIX "")
  set_target_properties(${PluginName} PROPERTIES IMPORT_PREFIX "")
endif()

#dedicated include dir for VapourSynth.h
target_include_directories(${ProjectName} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

find_package(PkgConfig REQUIRED)
PKG_CHECK_MODULES(LIBASS REQUIRED libass>=0.12.0)
target_include_directories(${PluginName} PRIVATE ${LIBASS_INCLUDE_DIRS})
target_link_libraries(${ProjectName} ${LIBASS_LINK_LIBRARIES})

if(BUILD_TESTING)
    add_executable(test_srt ../tests/test_srt.c sub.c)
    target_include_directories(test_srt PRIVATE . include ${LIBASS_INCLUDE_DIRS})
    target_link_libraries(test_srt PRIVATE ${LIBASS_LINK_LIBRARIES})
    add_test(NAME srt_lf COMMAND test_srt lf)
    add_test(NAME srt_crlf COMMAND test_srt crlf)
    add_test(NAME srt_buffer_boundaries COMMAND test_srt boundaries)
endif()

include(GNUInstallDirs)

install(TARGETS ${ProjectName} LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/vapoursynth")
