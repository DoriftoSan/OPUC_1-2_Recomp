cmake_minimum_required(VERSION 3.25)
project(opuc_pc C CXX)

# Chaîne : clang-cl (ABI MSVC) + lld-link, dans l'environnement Visual Studio
# (tools/msvcenv.bat) — nécessaire pour les dépendances précompilées d'Aurora.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Infos de débogage partout (piles d'appel lisibles en cas de plantage)
set(CMAKE_C_FLAGS_RELEASE "/O2 /Ob2 /DNDEBUG /Z7" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "/O2 /Ob2 /DNDEBUG /Z7" CACHE STRING "" FORCE)

# Moteur de rendu GX (WebGPU / D3D12)
set(AURORA_ENABLE_DVD OFF CACHE BOOL "" FORCE)
set(AURORA_ENABLE_CARD OFF CACHE BOOL "" FORCE)
add_subdirectory(ext/aurora EXCLUDE_FROM_ALL)

# Code recompilé de l'épisode : gen (UC1, ROUPAF) ou gen_RIUPAF (UC2)…
set(GEN_DIR ${CMAKE_SOURCE_DIR}/gen CACHE PATH "dossier du code recompilé")
file(GLOB GEN_SOURCES CONFIGURE_DEPENDS ${GEN_DIR}/*.cpp)
file(GLOB RUNTIME_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/*.cpp)

# Code recompilé : énorme, -O2 sans debug info pour garder des temps raisonnables
add_library(ppc_gen OBJECT ${GEN_SOURCES})
target_include_directories(ppc_gen PRIVATE runtime ${GEN_DIR})
target_compile_options(ppc_gen PRIVATE /O2 /EHsc -fno-strict-aliasing /clang:-fno-finite-loops -w)

add_executable(opuc ${RUNTIME_SOURCES} $<TARGET_OBJECTS:ppc_gen>)
target_include_directories(opuc PRIVATE runtime ${GEN_DIR})
target_compile_options(opuc PRIVATE /EHsc /Z7 -fno-strict-aliasing -Wno-microsoft-goto -Wno-deprecated-declarations)
target_compile_definitions(opuc PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_link_libraries(opuc PRIVATE aurora::core aurora::gx aurora::vi ${AURORA_SDL3_TARGET} dbghelp)
# pile hôte large : la profondeur d'appel invitée devient de la récursion hôte
target_link_options(opuc PRIVATE /STACK:67108864 /DEBUG)
aurora_copy_runtime_dlls(opuc)

# ---- Construction « séparée » pour le launcher (tools/package) --------------
# opuc.exe sans le code du jeu : il importe le code recompilé de game.dll, que
# le launcher compile chez l'utilisateur à partir de son propre disque.
# Les listes d'exports viennent de tools/package/mkdefs.py (dossier split/).
set(SPLIT_DIR ${CMAKE_BINARY_DIR}/split)
if(EXISTS ${SPLIT_DIR}/opuc_exports.def AND EXISTS ${SPLIT_DIR}/game.lib)
  add_executable(opuc_host ${RUNTIME_SOURCES})
  target_include_directories(opuc_host PRIVATE runtime ${GEN_DIR})
  target_compile_options(opuc_host PRIVATE /EHsc /Z7 -fno-strict-aliasing -Wno-microsoft-goto -Wno-deprecated-declarations)
  target_compile_definitions(opuc_host PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS OPUC_HOST_EXE)
  target_link_libraries(opuc_host PRIVATE aurora::core aurora::gx aurora::vi ${AURORA_SDL3_TARGET} dbghelp ${SPLIT_DIR}/game.lib)
  target_link_options(opuc_host PRIVATE /STACK:67108864 /DEBUG /DEF:${SPLIT_DIR}/opuc_exports.def)
  set_target_properties(opuc_host PROPERTIES OUTPUT_NAME opuc RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/host
                                             ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/host)
endif()
