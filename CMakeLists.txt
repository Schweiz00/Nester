cmake_minimum_required(VERSION 3.25)
# Hata ayiklama bilgisi .obj icinde: ortak PDB'ye yazmak paralel derlemeyi bekletiyordu
cmake_policy(SET CMP0141 NEW)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(Nester LANGUAGES C CXX RC)
string(REPLACE "/Zi" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT MSVC)
  message(FATAL_ERROR "Bu proje MSVC (Visual Studio) ile derlenir.")
endif()
add_link_options("/PDBALTPATH:%_PDB%")  # exe'ye derleyen bilgisayarin klasor yolu yazilmaz

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_subdirectory(third_party/ghidra)  # asagidaki ayarlardan once: onlar bizim kodumuz icin

add_compile_options(/utf-8 /MP $<$<COMPILE_LANGUAGE:CXX>:/permissive-> $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)

option(NESTER_IZLE "Gelistirme: cozucunun ara adimlarini yazdirabilir (NESTER_IR, NESTER_FN)" OFF)
if(NESTER_IZLE)
  add_compile_definitions(NESTER_IZLE)
endif()

option(NESTER_ASAN "AddressSanitizer ile derle (bozuk dosya testleri icin)" OFF)
if(NESTER_ASAN)
  add_compile_options(/fsanitize=address /Zi)
endif()

# --- Cekirdek: butun analiz motoru bu DLL'in icinde ---
file(GLOB CORE_SRC CONFIGURE_DEPENDS core/src/*.cpp core/src/*.h core/include/nester/*.h)
add_library(core SHARED ${CORE_SRC})
set_target_properties(core PROPERTIES OUTPUT_NAME nester_core)
target_compile_definitions(core PRIVATE NESTER_BUILD)
target_compile_options(core PRIVATE /W4)
target_include_directories(core PUBLIC core/include PRIVATE core/src)
target_link_libraries(core PRIVATE dbghelp psapi bcrypt wintrust crypt32 shell32 ole32 cabinet)
target_precompile_headers(core PRIVATE core/include/nester/common.h)

# --- Ikinci motor: Ghidra'nin cozucusu. Ayri DLL; cekirdek yalnizca gerektiginde yukler ---
add_library(motor SHARED motor/motor.cpp motor/polish.cpp)
set_target_properties(motor PROPERTIES OUTPUT_NAME nester_ghidra)
target_compile_options(motor PRIVATE /W3 /wd4018 /wd4244 /wd4267 /wd4311 /wd4312 /wd4302 /wd4099 /bigobj)
target_include_directories(motor PRIVATE core/src)
target_link_libraries(motor PRIVATE core "$<LINK_LIBRARY:WHOLE_ARCHIVE,ghidra>")

# --- Detect It Easy kurallari: JavaScript motoruyla birlikte ayri DLL; cekirdek gerektiginde yukler ---
add_library(quickjs STATIC third_party/quickjs/quickjs.c third_party/quickjs/dtoa.c third_party/quickjs/libregexp.c third_party/quickjs/libunicode.c)
set_target_properties(quickjs PROPERTIES C_STANDARD 11)
target_compile_definitions(quickjs PRIVATE QUICKJS_NG_BUILD _GNU_SOURCE _WIN32_WINNT=0x0601)
target_compile_options(quickjs PRIVATE /experimental:c11atomics /w $<$<CONFIG:Debug>:/O2>)
target_include_directories(quickjs SYSTEM INTERFACE third_party/quickjs)
file(GLOB KURAL_SRC CONFIGURE_DEPENDS kural/*.cpp kural/*.h)
add_library(kural SHARED ${KURAL_SRC})
set_target_properties(kural PROPERTIES OUTPUT_NAME nester_kural)
target_compile_options(kural PRIVATE /W4)
target_link_libraries(kural PRIVATE core quickjs bcrypt)
add_executable(kural_paketle tools/kural_paketle.cpp)
file(GLOB_RECURSE KURALLAR CONFIGURE_DEPENDS third_party/detect-it-easy/db/*)
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/kurallar.dat"
  COMMAND kural_paketle "${CMAKE_SOURCE_DIR}/third_party/detect-it-easy/db" "${CMAKE_BINARY_DIR}/kurallar.dat"
  DEPENDS ${KURALLAR} kural_paketle)

# --- Komut satiri ---
add_executable(cli cli/main.cpp cli/mcp.cpp)
set_target_properties(cli PROPERTIES OUTPUT_NAME nester-cli)
target_compile_options(cli PRIVATE /W4)
target_link_libraries(cli PRIVATE core)

# --- Arayuz ---
if(EXISTS "${CMAKE_SOURCE_DIR}/gui/main.cpp")
  file(GLOB GUI_SRC CONFIGURE_DEPENDS gui/*.cpp gui/*.h gui/*.rc gui/*.manifest)
  set(IMGUI third_party/imgui)
  add_executable(gui WIN32 ${GUI_SRC} ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp)
  set_target_properties(gui PROPERTIES OUTPUT_NAME Nester)
  target_include_directories(gui PRIVATE gui ${IMGUI})
  target_compile_definitions(gui PRIVATE IMGUI_DEFINE_MATH_OPERATORS IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
  target_compile_options(gui PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4>)
  target_precompile_headers(gui PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_SOURCE_DIR}/gui/app.h>")
  set_source_files_properties(${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  target_link_libraries(gui PRIVATE core d3d11 dxgi d3dcompiler dwmapi shell32 comdlg32 ole32 windowscodecs)
endif()

# --- Kurulum programi: tek dosya, baska hicbir sey istemez. paket.bat programin dosyalarini icine koyar ---
add_executable(kur WIN32 kur/kur.cpp kur/kur.rc kur/kur.manifest)
set_target_properties(kur PROPERTIES OUTPUT_NAME nester-kur MSVC_RUNTIME_LIBRARY MultiThreaded)
target_compile_options(kur PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4>)
target_link_options(kur PRIVATE /INCREMENTAL:NO /DEBUG:NONE /DEPENDENTLOADFLAG:0x800)

# --- Veri dosyalari exe'nin yanina ---
add_custom_target(veri ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/bin/data"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${CMAKE_SOURCE_DIR}/data" "${CMAKE_BINARY_DIR}/bin/data"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/kurallar.dat" "${CMAKE_BINARY_DIR}/bin/data/kurallar.dat"
  DEPENDS "${CMAKE_BINARY_DIR}/kurallar.dat")

# --- Testler (tests\ klasoru) ---
option(NESTER_TESTS "Test programlarini da derle" ON)
if(NESTER_TESTS)
  add_executable(decode_check tests/decode_check.cpp)
  target_link_libraries(decode_check PRIVATE core)
  add_executable(asm_check tests/asm_check.cpp)
  target_link_libraries(asm_check PRIVATE core)
  add_executable(func_check tests/func_check.cpp)
  target_link_libraries(func_check PRIVATE core dbghelp)
  add_executable(bozuk_check tests/bozuk_check.cpp)
  target_link_libraries(bozuk_check PRIVATE core dbghelp)
  add_executable(emu_check tests/emu_check.cpp)
  target_link_libraries(emu_check PRIVATE core)
  add_executable(ad_check tests/ad_check.cpp)
  target_link_libraries(ad_check PRIVATE core dbghelp)
  add_executable(cozad_check tests/cozad_check.cpp)
  target_link_libraries(cozad_check PRIVATE core)
  add_executable(sembol_check tests/sembol_check.cpp core/src/symbolic.cpp)
  target_include_directories(sembol_check PRIVATE core/include core/src)
  target_precompile_headers(sembol_check PRIVATE core/include/nester/common.h)
  add_executable(kural_check tests/kural_check.cpp kural/imza.cpp kural/net.cpp kural/pe.cpp)
  target_include_directories(kural_check PRIVATE kural)
  target_link_libraries(kural_check PRIVATE core)
  add_executable(imza_uret tools/imza_uret.cpp)
  target_link_libraries(imza_uret PRIVATE core)
endif()
