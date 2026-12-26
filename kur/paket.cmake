# Dagitilacak klasoru, zip'i ve kurulum programini hazirlar; paket.bat cagirir.
#   cmake -DBIN=<derleme>/bin -DCIK=<cikti klasoru> -P kur/paket.cmake      (VCToolsRedistDir ortamda olmali)
cmake_minimum_required(VERSION 3.25)
set(KOK "${CMAKE_CURRENT_LIST_DIR}/..")
set(D "${CIK}/Nester")
file(REMOVE_RECURSE "${D}")
file(REMOVE "${CIK}/Nester.zip" "${CIK}/Nester-Kur.exe")

# Hata ayiklama dosyalari ve test programlari pakete girmez: yalniz burada yazanlar
foreach(f Nester.exe nester-cli.exe nester_core.dll nester_ghidra.dll nester_kural.dll nester-uzak.exe data/kurallar.dat
          x64dbg/x64/nester-ayikla64.exe x64dbg/x32/nester-ayikla32.exe x64dbg/x64/nester-suzgec64.exe x64dbg/x32/nester-suzgec32.exe
          nester-kur.exe)
  if(NOT EXISTS "${BIN}/${f}")
    message(FATAL_ERROR "Eksik: ${BIN}/${f} (once build.bat)")
  endif()
endforeach()
file(COPY "${BIN}/Nester.exe" "${BIN}/nester-cli.exe" "${BIN}/nester_core.dll" "${BIN}/nester_ghidra.dll" "${BIN}/nester_kural.dll" "${BIN}/nester-uzak.exe"
          "${KOK}/data" "${KOK}/LICENSE" DESTINATION "${D}")
file(COPY "${BIN}/data/kurallar.dat" DESTINATION "${D}/data")
file(COPY "${BIN}/x64dbg" DESTINATION "${D}" PATTERN "*.pdb" EXCLUDE PATTERN "*.ilk" EXCLUDE PATTERN "*.lib" EXCLUDE PATTERN "*.exp" EXCLUDE
     PATTERN "*.log" EXCLUDE PATTERN "plugins" EXCLUDE)

# Dış VMP araçlarından yalnız izin verici lisanslı vmpfix pakete girer; NoVmp, VMPAttack ve VMPDump keystone (GPL-2.0)
# ile GPL-3.0'ı birleştirdiği için dağıtılamaz, yerelde derlenir (third_party/KAYNAKLAR.txt)
set(VK "${KOK}/third_party/vmp-araclari")
if(EXISTS "${KOK}/build-vmp/bin/vmpfix.exe")
  file(COPY "${KOK}/build-vmp/bin/vmpfix.exe" DESTINATION "${D}/araclar")
  foreach(l "_bag/vmpfix/LICENSE;vmpfix" "_bag/vmpfix/Blackbone/LICENSE;Blackbone" "_bag/zydis/LICENSE;Zydis" "_bag/zydis/dependencies/zycore/LICENSE;Zycore"
            "_bag/argparse/LICENSE;argparse" "_bag/linux-pe/LICENSE.md;linux-pe")
    list(GET l 0 kaynak)
    list(GET l 1 ad)
    if(EXISTS "${VK}/${kaynak}")
      file(READ "${VK}/${kaynak}" t)
      file(APPEND "${D}/araclar/vmpfix-lisanslar.txt" "==== ${ad}\n${t}\n")
    endif()
  endforeach()
endif()

# Visual C++ calisma zamani programin yaninda durur: karsi bilgisayara ayrica bir sey kurulmaz
file(TO_CMAKE_PATH "$ENV{VCToolsRedistDir}" CRT)
foreach(b x64 x86)
  file(GLOB k "${CRT}/${b}/Microsoft.VC*.CRT")
  set(CRT_${b} "${k}/vcruntime140.dll" "${k}/msvcp140.dll")
  if(b STREQUAL "x64")
    list(APPEND CRT_${b} "${k}/vcruntime140_1.dll")
  endif()
  foreach(f ${CRT_${b}})
    if(NOT EXISTS "${f}")
      message(FATAL_ERROR "Visual C++ calisma zamani bulunamadi: ${f}")
    endif()
  endforeach()
endforeach()
file(COPY ${CRT_x64} DESTINATION "${D}")
file(COPY ${CRT_x64} DESTINATION "${D}/x64dbg/x64")
file(COPY ${CRT_x86} DESTINATION "${D}/x64dbg/x32")

execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf Nester.zip --format=zip Nester WORKING_DIRECTORY "${CIK}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${BIN}/nester-kur.exe" --paketle "${D}" "${CIK}/Nester-Kur.exe" COMMAND_ERROR_IS_FATAL ANY)
foreach(f Nester.zip Nester-Kur.exe)
  file(SIZE "${CIK}/${f}" n)
  math(EXPR n "${n} / 1048576")
  message("Hazir: ${CIK}/${f} (${n} MB)")
endforeach()
