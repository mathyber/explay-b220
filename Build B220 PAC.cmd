@echo off
rem One click: the CUT firmware as a PAC for UpgradeDownload, plus the memory card files.
rem Always rebuilds the whole chain from the current sources and icons (SD Apps ->
rem Nokia font -> white clock -> CUT -> PAC, about 15 s): a step kept from an older
rem build would silently bring old code. JARs from the jars\ folder go into the
rem card's JAVA\ folder; JAVA.GO1 and BROWSER.GO1 come built from klavisch-java and
rem klavisch-browser next to this folder. At the end the folder with the PAC opens.
setlocal EnableDelayedExpansion
cd /d "%~dp0"
set PY=.venv\Scripts\python.exe
if not exist "%PY%" (
    echo Project Python was not found. See README.md.
    goto failed
)
set FONT=analysis\donor-fonts\font\NokiaStandardMultiscript.ttf
set CUT=analysis\firmware-patches\cut
set CARD=analysis\phone-card

if not exist "%FONT%" (
    echo The main font was not found: %FONT%
    echo Put NokiaStandardMultiscript.ttf there, see docs\firmware\CUT_RU.md.
    goto failed
)
echo [1/5] SD Apps
"%PY%" -X utf8 -m tools.build_sd_app >nul || goto failed
echo [2/5] Main font
"%PY%" -X utf8 -m tools.build_font_patch --font "%FONT%" --directory "analysis\firmware-patches\main-font" --large-height 15 --small-height 13 --wide-cells >nul || goto failed
echo [3/5] White clock
"%PY%" -X utf8 -m tools.build_white_clock >nul || goto failed
echo [4/5] CUT firmware and PAC
"%PY%" -X utf8 -m tools.build_cut >nul || goto failed
"%PY%" -X utf8 -m tools.build_pac || goto failed

echo [5/5] Memory card files
set JARS=
for %%J in (jars\*.jar) do set JARS=!JARS! --jar "%%J"
"%PY%" -X utf8 -m tools.build_phone_card !JARS!
if errorlevel 1 (
    echo.
    echo The card files were not built; the PAC is ready anyway.
    echo Programs need Zig: see README.md, "Build".
)
echo Java and the browser are copied from ..\klavisch-java\build and
echo ..\klavisch-browser\build: build them there first (see their README).

echo.
echo ================================================================
echo  PAC:  %CUT%\B220_CUT.pac
echo  Card: contents of %CARD%\ go to the ROOT of the memory card
echo.
echo  Flashing: UpgradeDownload - load the PAC (again, if it was open),
echo  Start, then connect the switched-off phone by USB holding the
echo  LEFT soft key. A timeout at _POWEROFF_ at the very end is harmless.
echo ================================================================
explorer /select,"%CD%\%CUT%\B220_CUT.pac"
pause
exit /b 0

:failed
echo.
echo BUILD FAILED, see the messages above.
pause
exit /b 1
