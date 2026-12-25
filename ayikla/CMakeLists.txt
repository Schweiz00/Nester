# Hata ayiklayici: x64dbg motorunu calistiran yardimci program. Neshter ana programdan bagimsiz bir derleme agacidir,
# 64 ve 32 bit icin birer kez derlenir: nester-ayikla64.exe, nester-ayikla32.exe
cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0141 NEW)
project(NesterAyikla LANGUAGES C CXX RC)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT NESTER_BIN)
  set(NESTER_BIN "${CMAKE_BINARY_DIR}/bin")
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${NESTER_BIN}/x64dbg/x64")
else()
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${NESTER_BIN}/x64dbg/x32")
endif()
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
add_link_options("/PDBALTPATH:%_PDB%")  # exe'ye derleyen bilgisayarin klasor yolu yazilmaz

# x64dbg'nin bekledigi kucuk kitapliklarin yerine gecenler: assembler ve ad cozucu Neshter'inkidir
add_library(x_ek STATIC yerine.cpp cekirdek.cpp)
target_compile_options(x_ek PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus /FInester/common.h)
target_compile_definitions(x_ek PRIVATE NESTER_BUILD UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_include_directories(x_ek PRIVATE ../core/include ../third_party/x64dbg/dbg)
add_subdirectory(../third_party/x64dbg x64dbg)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(BIT 64)
else()
  set(BIT 32)
endif()
add_executable(ayikla ana.cpp cagri.cpp cagri.h denetim.cpp denetim.h ../core/src/link.cpp nokta.cpp nokta.h pencere.cpp pencere.h tara.cpp tara.h ceviri.h)
target_compile_options(ayikla PRIVATE /utf-8 /W3 /permissive- /Zc:__cplusplus /FInester/common.h)
target_compile_definitions(ayikla PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS NESTER_BUILD)
target_include_directories(ayikla PRIVATE ../core/include ../third_party/x64dbg)
set_target_properties(ayikla PROPERTIES OUTPUT_NAME nester-ayikla${BIT})
target_link_libraries(ayikla PRIVATE x_ek x_bridge x_dbg x_titan shell32 delayimp)
# Motorun DLL'i kayit klasorunu yuklenirken okur: BridgeInit'ten once yuklenmemeli
target_link_options(ayikla PRIVATE /INCREMENTAL:NO /DELAYLOAD:x${BIT}dbg.dll /DELAYLOAD:TitanEngine.dll)

# DLL'leri tek basina calistiran yukleyici
add_executable(yukle WIN32 yukle.cpp)
target_compile_options(yukle PRIVATE /utf-8 /W3)
target_compile_definitions(yukle PRIVATE UNICODE _UNICODE)
set_target_properties(yukle PROPERTIES OUTPUT_NAME nester-yukle${BIT})
target_link_libraries(yukle PRIVATE shell32)
target_link_options(yukle PRIVATE /INCREMENTAL:NO /DEBUG:NONE)

# Uzaktan hata ayiklamanin oteki bilgisayardaki ucu: tek dosya, hicbir seye bagli degil, 32 bit (iki Windows'ta da calisir)
if(BIT EQUAL 32)
  add_executable(uzak ../uzak/uzak.cpp ../core/src/channel.cpp ../core/src/link.cpp)
  target_compile_options(uzak PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus)
  target_compile_definitions(uzak PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  set_target_properties(uzak PROPERTIES OUTPUT_NAME nester-uzak MSVC_RUNTIME_LIBRARY MultiThreaded RUNTIME_OUTPUT_DIRECTORY "${NESTER_BIN}")
  target_link_options(uzak PRIVATE /INCREMENTAL:NO /DEBUG:NONE /DEPENDENTLOADFLAG:0x800)
endif()

# Bellek denetimi: calisan surecleri PE-sieve'in tarayicilarindan gecirir. Taranan zararli ona zarar verse bile Neshter
# etkilenmesin diye ayri programdir
add_subdirectory(../third_party/pe-sieve pe-sieve)
add_executable(suzgec ../suzgec/ana.cpp ../suzgec/tara.cpp ../suzgec/bellek.cpp ../core/src/link.cpp ../suzgec/suzgec.manifest)
target_compile_options(suzgec PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus)
target_compile_definitions(suzgec PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
set_target_properties(suzgec PROPERTIES OUTPUT_NAME nester-suzgec${BIT} MSVC_RUNTIME_LIBRARY MultiThreaded)
target_link_libraries(suzgec PRIVATE x_pesieve psapi ntdll shlwapi imagehlp dbghelp user32)
target_link_options(suzgec PRIVATE /INCREMENTAL:NO /DEBUG:NONE /DEPENDENTLOADFLAG:0x800)

# Neshter ile gelen x64dbg eklentileri (third_party/x64dbg-eklentiler): kaynaklarindan derlenir, program onlari klasorden bulur
set(EK ../third_party/x64dbg-eklentiler)
foreach(E StackContains TimeStampFormat regstep LabelPEB PEHeaderDumpUtilities rtti TitanHide)
  file(GLOB ES ${EK}/${E}/*.cpp ${EK}/${E}/Lib/*.cpp)
  add_library(ek_${E} MODULE ${ES})
  set_target_properties(ek_${E} PROPERTIES OUTPUT_NAME ${E} PREFIX "" SUFFIX .dp${BIT} CXX_STANDARD 17
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/eklentiler" ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/ek")
  target_compile_options(ek_${E} PRIVATE /utf-8 /w /EHsc /permissive /Zc:strictStrings-)
  target_compile_definitions(ek_${E} PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_include_directories(ek_${E} PRIVATE sdk ${EK}/${E} ../third_party/x64dbg ../third_party/x64dbg/bridge ../third_party/x64dbg/dbg)
  target_link_libraries(ek_${E} PRIVATE x_dbg x_bridge x_titan user32)
  target_link_options(ek_${E} PRIVATE /INCREMENTAL:NO /DEBUG:NONE)
endforeach()

# ScyllaHide (third_party/x64dbg-eklentiler/ScyllaHide, GPLv3): hata ayiklanan programa kanca DLL'i yerlestirip
# hata ayiklayiciyi gizler. Eklenti, kanca DLL'i ve ayar dosyasi eklentiler klasorunde yan yana durur
enable_language(ASM_MASM)
set(SH ${EK}/ScyllaHide)
set(SH_OUT "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/eklentiler")
if(BIT EQUAL 64)
  set(SH_ARCH x64)
else()
  set(SH_ARCH x86)
endif()
set(SH_DEFS UNICODE _UNICODE WIN32_NO_STATUS _CRT_SECURE_NO_WARNINGS WINVER=0x0601 _WIN32_WINNT=0x0601 NTDDI_VERSION=0x06010000)
add_library(sh_scylla STATIC ${SH}/Scylla/Logger.cpp ${SH}/Scylla/PebHider.cpp ${SH}/Scylla/Settings.cpp ${SH}/Scylla/OsInfo.cpp
  ${SH}/Scylla/Peb.cpp ${SH}/Scylla/User32Loader.cpp ${SH}/Scylla/Util.cpp ${SH}/Scylla/Version.cpp)
file(GLOB SH_DISTORM ${SH}/3rdparty/distorm/*.c)
add_library(sh_distorm STATIC ${SH_DISTORM})
foreach(T sh_scylla sh_distorm)
  target_compile_options(${T} PRIVATE /utf-8 /w /GS- /Zc:threadSafeInit-)
  target_compile_definitions(${T} PRIVATE ${SH_DEFS})
  target_include_directories(${T} PRIVATE ${SH} ${SH}/3rdparty)
  set_target_properties(${T} PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded)
endforeach()

# Kanca DLL'i C kitapligi kullanmaz, yalniz ntdll'e baglanir
add_library(sh_hook SHARED ${SH}/HookLibrary/DllMain.cpp ${SH}/HookLibrary/HookedFunctions.cpp ${SH}/HookLibrary/HookHelper.cpp
  ${SH}/Scylla/VersionPatch.cpp ${SH}/HookLibrary/InstrumentationCallback${SH_ARCH}.asm ${SH}/HookLibrary/Export.def)
set_source_files_properties(${SH}/HookLibrary/InstrumentationCallbackx86.asm PROPERTIES COMPILE_OPTIONS /safeseh)
set_target_properties(sh_hook PROPERTIES OUTPUT_NAME HookLibrary${SH_ARCH} MSVC_RUNTIME_LIBRARY MultiThreaded
  RUNTIME_OUTPUT_DIRECTORY "${SH_OUT}" ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/ek")
target_compile_options(sh_hook PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8 /w /GS- /O1 /Oy /EHs-c- /Zc:threadSafeInit->)
target_compile_definitions(sh_hook PRIVATE ${SH_DEFS} HOOKLIBRARY_EXPORTS)
target_include_directories(sh_hook PRIVATE ${SH} ${SH}/3rdparty)
if(BIT EQUAL 64)
  set(SH_MACHINE X64)
else()
  set(SH_MACHINE X86)
endif()
set(SH_CRT "${CMAKE_BINARY_DIR}/ek/ntdll_crt.lib")
add_custom_command(OUTPUT ${SH_CRT} COMMAND ${CMAKE_AR} /nologo /def:${CMAKE_CURRENT_SOURCE_DIR}/${SH}/HookLibrary/ntdll_crt.def /machine:${SH_MACHINE} /out:${SH_CRT}
  DEPENDS ${SH}/HookLibrary/ntdll_crt.def)
add_custom_target(sh_crt DEPENDS ${SH_CRT})
add_dependencies(sh_hook sh_crt)
target_link_libraries(sh_hook PRIVATE ntdll ${SH_CRT})
target_link_options(sh_hook PRIVATE /NODEFAULTLIB /INCREMENTAL:NO /DEBUG:NONE /SAFESEH:NO)

add_library(ek_ScyllaHide MODULE ${SH}/ScyllaHideX64DBGPlugin/ScyllaHideX64DBGPlugin.cpp ${SH}/ScyllaHideX64DBGPlugin/ScyllaHideX64DBGPlugin.rc
  ${SH}/InjectorCLI/ApplyHooking.cpp ${SH}/InjectorCLI/DynamicMapping.cpp ${SH}/InjectorCLI/RemoteHook.cpp
  ${SH}/PluginGeneric/AttachDialog.cpp ${SH}/PluginGeneric/Injector.cpp ${SH}/PluginGeneric/OptionsDialog.cpp ${SH}/Scylla/VersionPatch.cpp
  ${SH}/Nester/izle.cpp)
set_target_properties(ek_ScyllaHide PROPERTIES OUTPUT_NAME ScyllaHide PREFIX "" SUFFIX .dp${BIT} CXX_STANDARD 17 MSVC_RUNTIME_LIBRARY MultiThreaded
  LIBRARY_OUTPUT_DIRECTORY "${SH_OUT}" ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/ek")
target_compile_options(ek_ScyllaHide PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8 /w /EHsc /permissive /Zc:strictStrings- /Zc:threadSafeInit->)
target_compile_definitions(ek_ScyllaHide PRIVATE ${SH_DEFS} X64DBG _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS)
target_include_directories(ek_ScyllaHide PRIVATE ${SH} ${SH}/3rdparty ../third_party/x64dbg)
target_link_libraries(ek_ScyllaHide PRIVATE sh_scylla sh_distorm x_dbg x_bridge ntdll psapi shlwapi comctl32 user32 gdi32 comdlg32 advapi32 shell32)
target_link_options(ek_ScyllaHide PRIVATE /INCREMENTAL:NO /DEBUG:NONE)
add_dependencies(ek_ScyllaHide sh_hook)
add_custom_command(TARGET ek_ScyllaHide POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/${SH}/ConfigCollection/scylla_hide.ini ${SH_OUT}/scylla_hide.ini)
