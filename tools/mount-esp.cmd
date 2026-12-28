@echo off
setlocal EnableDelayedExpansion
:: Mount or unmount Nubia Z60 Ultra ESP partition on Windows (Run as Administrator)

net session >nul 2>&1
if errorlevel 1 (
    echo Please right-click this file and choose "Run as Administrator".
    pause
    exit /b 1
)

echo ========================================================
echo   Nubia Z60 Ultra (cerro) - Windows ESP Mount Helper
echo ========================================================
echo.
echo Listing disks and FAT32 volumes...
powershell -NoProfile -Command "Get-Disk | Where-Object {$_.BusType -eq 'USB'} | Format-Table Number,FriendlyName,@{N='SizeGB';E={[math]::Round($_.Size/1GB,1)}} -AutoSize"
echo.
set /p DISKNUM="Enter USB Disk Number of the phone (e.g. 2): "
if "%DISKNUM%"=="" exit /b 1

echo.
echo Partitions on Disk %DISKNUM%:
powershell -NoProfile -Command "Get-Partition -DiskNumber %DISKNUM% | Format-Table PartitionNumber,DriveLetter,@{N='SizeMB';E={[math]::Round($_.Size/1MB,0)}},GptType -AutoSize"
echo.
set /p PARTNUM="Enter ESP Partition Number (usually 13, ~512 MB) [13]: "
if "%PARTNUM%"=="" set PARTNUM=13
set /p LETTER="Drive letter to assign [Z]: "
if "%LETTER%"=="" set LETTER=Z

echo.
echo Assigning %LETTER%: to Disk %DISKNUM% Partition %PARTNUM%...
(
  echo select disk %DISKNUM%
  echo select partition %PARTNUM%
  echo assign letter=%LETTER%
) | diskpart >nul

echo.
echo Done! ESP is now accessible at %LETTER%:\
explorer %LETTER%:\
echo.
echo Press any key AFTER you finish copying files to safely remove letter %LETTER%: ...
pause >nul

(
  echo select disk %DISKNUM%
  echo select partition %PARTNUM%
  echo remove letter=%LETTER%
) | diskpart >nul
echo Letter %LETTER%: removed. Now use "Safely Remove Hardware" in the tray before exiting Mass Storage!
pause
