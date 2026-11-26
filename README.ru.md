# Nubia Z60 Ultra (`cerro` / `NX721J`) — EDK2 UEFI и меню тройной загрузки

**[English](README.md) | [Русский](README.ru.md)**

> **Нужен Arch Linux ARM (120 Гц OLED, Adreno 750, Wi-Fi 7, 4G LTE, стереодинамики + микрофон)?**
> Переходите во второй репозиторий: **[param0/Nubia-Z60-Ultra-ArchLinuxARM](https://github.com/param0/Nubia-Z60-Ultra-ArchLinuxARM)**

Кастомная прошивка **EDK2 / `edk2-msm`** UEFI для **Nubia Z60 Ultra (`cerro` / `NX721J`, Qualcomm SM8650 / Snapdragon 8 Gen 3)** с графическим меню тройной загрузки:
- **Arch Linux ARM (`aarch64`)** через `systemd-boot` (`\EFI\linux\bootaa64.efi`)
- **Стоковый Android** (`\EFI\android\boot.img`)
- **[AERA Recovery](https://github.com/param0/aera-cerro-build)** (`\EFI\recovery\recovery.img`)

Готовый подписанный (AVB v2) образ **`boot-uefi-cerro.img`** лежит в **[Релизах (Releases)](https://github.com/param0/Nubia-Z60-Ultra-UEFI/releases)**.

---

## Что было сделано

1. **Порт `edk2-msm` на SM8650 (`cerro`):**
   - Добавлены конфигурации и драйверы `Platform/Nubia/sm8650`, `Platform/Qualcomm/sm8650`, `Silicon/Qualcomm/sm8650`, `configs/sm8650.conf`, `configs/devices/cerro.conf`, `ClockStubDxe`, `IortDtDxe` и вывод логов на экран (`FrameBufferSerialPortLib.c`).
   - Собрано графическое загрузочное меню **`BootMenu`** (`BootMenu/`) с навигацией кнопками громкости и питания, таймером и иконками.
2. **Исправление карты памяти на 10 ГБ ОЗУ (`PlatformMemoryMapLib.c`):**
   - Изначально Linux, запущенный из UEFI, видел только ~600 МБ ОЗУ, потому что верхние регионы памяти (`0x880000000+`) были помечены как `Reserv` в `Silicon/Qualcomm/sm8650/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c`.
   - Перевели верхние регионы ОЗУ из `Reserv` в `Conv` — теперь Linux видит полные **10 ГБ (`9.8 GiB` доступно)**.
3. **Подпись AVB v2:**
   - Образ подписан через `avbtool` (`testkey_rsa2048.pem`, размер раздела 96 МБ / `100663296` байт), поэтому разблокированный загрузчик Nubia запускает его из `boot_a` без ошибок.

<details>
<summary><b>Подробный технический разбор: что именно было сделано и как решались проблемы (нажмите, чтобы раскрыть)</b></summary>

### 1. Портирование `edk2-msm` на Qualcomm SM8650 (`cerro` / `NX721J`)
- **Извлечение проприетарных DXE/XBL-бинарников:** На SM8650 для инициализации UFS, PMIC, экрана, тактирования и SMMU в UEFI требуются родные DXE-драйверы из прошивки телефона. С помощью скриптов `port/collect-fw.sh`, `port/import-blobs.py` и `port/patch-blobs.py` бинарники были извлечены и интегрированы в `Platform/Nubia/sm8650` и `Platform/Qualcomm/sm8650`.
- **Отладка раннего старта на экране (`FrameBufferSerialPortLib.c`):** Так как на собранном телефоне нет UART, мы расширили `FrameBufferSerialPortLib.c` (+210 строк) для вывода логов EDK2/DXE прямо на OLED-фреймбуфер `1116×2480`, что позволило видеть каждое зависание и исключение прямо на экране.
- **Кастомные DXE-драйверы (`ClockStubDxe`, `IortDtDxe`) и фиксы UFS:** Добавлены `ClockStubDxe` и `IortDtDxe` в `Platform/RenegadePkg/Drivers/`, а также патчи инициализации UFS/ICE (`port/patch-ice-skip.py`, `port/patch-ufs-timeout.py`), благодаря чему UEFI стабильно видит разделы UFS (`sda`, `sde`) и монтирует FAT32-раздел `ESP`.

### 2. Исправление бага «600 МБ ОЗУ» → полные 10 ГБ ОЗУ (`PlatformMemoryMapLib.c`)
- **Проблема:** При первом запуске mainline Linux `7.2` через UEFI команда `free -h` показывала всего ~600 МБ ОЗУ — система мгновенно падала по OOM при старте systemd/Phosh.
- **Причина:** В файле `Silicon/Qualcomm/sm8650/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c` верхние регионы физической памяти (`0x880000000` и выше) были помечены как `Reserv` (EFI Reserved Memory) вместо `Conv` (EFI Conventional Memory), поэтому EFI-стаб Linux отбрасывал более 9 ГБ памяти.
- **Решение:** Перевели верхние регионы ОЗУ из `Reserv` в `Conv`, пересобрали `boot-cerro.img` и переподписали AVB v2. Теперь Linux стабильно видит **`9.8 GiB` доступной ОЗУ (10 ГБ)**.

### 3. Графическое меню тройной загрузки (`BootMenu/`)
- Написано отдельное UEFI-приложение (`BootMenu.c`, `Config.c`, `Draw.c`, `Png.c`, `Font.c`), настраиваемое через `menu.conf` на разделе ESP.
- Поддерживает управление кнопками Громкость +/- и Питание, таймер автозагрузки и запуск:
  - `\EFI\linux\bootaa64.efi` (`systemd-boot` → Arch Linux ARM)
  - `\EFI\android\boot.img` (Стоковый Android)
  - `\EFI\recovery\recovery.img` (AERA Recovery)

### 4. Подпись AVB v2 и почему для прошивки нужен AERA Recovery
- Раздел `boot_a` на Nubia Z60 Ultra имеет размер `100663296` байт (96 МБ) и проверяет наличие AVB hash footer даже при разблокированном загрузчике. Подпись через `avbtool add_hash_footer --algorithm SHA256_RSA2048 --key testkey_rsa2048.pem` даёт корректный загрузочный `boot-uefi-cerro.img`.
- **Почему не UEFI Mass Storage:** В режиме UEFI Mass Storage аппаратный watchdog Qualcomm перезагружает телефон через ~90–120 секунд длительной записи. В **AERA Recovery** работает полноценное ядро Linux, watchdog обслуживается, а передача образов по ADB идёт на скорости ~230 МБ/с.

</details>

---

## Что работает и что не работает

### Работает
- Полноценный запуск UEFI на Nubia Z60 Ultra (`cerro` / `NX721J`, SM8650) из раздела `boot_a`
- Нативный фреймбуфер (`1116×2480`) и графическое меню тройной загрузки (`BootMenu`)
- **10 ГБ ОЗУ** в Linux (`systemd-boot` + mainline Linux 7.2)
- Чтение UFS-накопителя (обнаружение FAT32-раздела `ESP` и запуск `bootaa64.efi`)
- Тройная загрузка: **Arch Linux ARM**, **Android**, **AERA Recovery**
- Управление кнопками Громкость +/- и Питание в меню UEFI

### Не работает / известные ограничения
- **UEFI USB Mass Storage** упирается в аппаратный watchdog Qualcomm (~90–120 сек) при копировании больших файлов — для прошивки и переноса образов используйте **AERA Recovery (ADB)**.
- UEFI SMBIOS сообщает тип корпуса `laptop` (в Arch Linux это переопределяется через `hostnamectl`).
- Собрано под Nubia Z60 Ultra (`NX721J`, SM8650); для других устройств на SM8650 нужны свои карта памяти и DXE-бинарники.

---

## Быстрая установка (через AERA Recovery)

> **Важно:** требуется разблокированный загрузчик. **Обязательно сделайте бэкап родных `boot_a` и `recovery_a` перед прошивкой!**

1. Скачайте **`boot-uefi-cerro.img`** из раздела **[Releases](https://github.com/param0/Nubia-Z60-Ultra-UEFI/releases)** и сверьте контрольную сумму (`SHA256SUMS.txt`).
2. Загрузите телефон в **AERA Recovery** и подключите по USB-C к ПК (ADB).
3. Сделайте резервные копии родного `boot_a` (Android) и `recovery_a` (AERA Recovery):
   ```bash
   adb shell "dd if=/dev/block/by-name/boot_a of=/tmp/stock_boot_a.img bs=4M"
   adb shell "dd if=/dev/block/by-name/recovery_a of=/tmp/aera_recovery.img bs=4M"
   adb pull /tmp/stock_boot_a.img ./stock_boot_a.img
   adb pull /tmp/aera_recovery.img ./aera_recovery.img
   ```
4. Скопируйте `stock_boot_a.img` в `\EFI\android\boot.img`, а `aera_recovery.img` — в `\EFI\recovery\recovery.img` на FAT32-разделе **ESP** (подробная инструкция по разметке разделов и монтированию ESP находится в репозитории **[Nubia-Z60-Ultra-ArchLinuxARM](https://github.com/param0/Nubia-Z60-Ultra-ArchLinuxARM/blob/main/README.ru.md)**).
5. Прошейте UEFI в `boot_a` через ADB в AERA Recovery (либо через `fastboot flash boot_a boot-uefi-cerro.img`):
   ```bash
   adb push boot-uefi-cerro.img /tmp/boot-uefi-cerro.img
   adb shell "dd if=/tmp/boot-uefi-cerro.img of=/dev/block/by-name/boot_a bs=4M && sync"
   adb reboot
   ```

### Откат на стоковый загрузчик Android
Зайдите в fastboot (`Громкость-` + `Питание`) или AERA Recovery и верните бэкап:
```bash
fastboot flash boot_a stock_boot_a.img
```

---

## Как собрать самостоятельно из исходников

### Зависимости (Arch Linux / Ubuntu / Fedora)
- `aarch64-linux-gnu-gcc` (или `clang` + `lld`), `nasm`, `iasl`, `python3`, `git`, `uuid-dev` / `util-linux`, `avbtool`

### Пошаговая сборка
1. Клонируйте `edk2-porting/edk2-msm` (с подмодулями) и примените наш патч и оверлей `cerro`:
   ```bash
   git clone --recursive https://github.com/edk2-porting/edk2-msm.git
   cd edk2-msm
   git apply /path/to/Nubia-Z60-Ultra-UEFI/edk2-msm-cerro/edk2-msm-core.patch
   cp -r /path/to/Nubia-Z60-Ultra-UEFI/edk2-msm-cerro/overlay/* ./
   ```
2. Извлеките проприетарные DXE-бинарники Qualcomm SM8650 из разделов `xbl_a` / `abl_a` вашего устройства в `Platform/EFI_Binaries/` (см. скрипты `port/collect-fw.sh` и `port/import-blobs.py`).
3. Соберите образ для `cerro`:
   ```bash
   ./build.sh -d cerro
   ```
4. Подпишите `boot-cerro.img` под 96 МБ раздел `boot_a` с помощью `avbtool`:
   ```bash
   cp boot-cerro.img boot-uefi-cerro.img
   avbtool add_hash_footer \
     --image boot-uefi-cerro.img \
     --partition_name boot \
     --partition_size 100663296 \
     --key testkey_rsa2048.pem \
     --algorithm SHA256_RSA2048
   ```

---

## Следующий шаг: установка Arch Linux ARM

После установки UEFI переходите к полной инструкции по разметке разделов, монтированию ESP и установке Arch Linux ARM + Phosh 120 Гц:
👉 **[param0/Nubia-Z60-Ultra-ArchLinuxARM](https://github.com/param0/Nubia-Z60-Ultra-ArchLinuxARM/blob/main/README.ru.md)**

## Благодарности
- [edk2-porting/edk2-msm](https://github.com/edk2-porting/edk2-msm) и Renegade Project
- [LOA_Nubia_Z60U](https://github.com/ycrrongos/LOA_Nubia_Z60U)
- AERA Recovery
