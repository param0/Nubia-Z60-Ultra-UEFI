<div align="center">

<img src="assets/cerro-uefi.svg" width="96" height="96" alt="Cerro UEFI Icon"/>

# Nubia Z60 Ultra — EDK2 UEFI

**Единый EDK2 UEFI с нативным тачскрином и мультибутом для Nubia Z60 Ultra (`SM8650-AB`) и Z60 Ultra Leading Version (`SM8650-AC`, `cerro` / `NX721J`).**

Запускайте **Android**, **Arch Linux ARM**, **Windows ARM**, **загрузочные USB-флешки** и любые свои ОС со строгим OLED-интерфейсом, работающим тачскрином Goodix GT9916, зарядкой в меню и оффлайн-зарядкой, стабильным USB Mass Storage и кроссплатформенными скриптами для **Windows / Linux / macOS**.

![Device](https://img.shields.io/badge/Устройство-Z60%20Ultra%20%2B%20Leading%20(SM8650--AB%2FAC)-283852?style=flat-square)
![Touch](https://img.shields.io/badge/Тачскрин-Goodix%20GT9916%20(RPMh%20%2B%20SPI4)-191D24?style=flat-square)
![RAM](https://img.shields.io/badge/ОЗУ-Авто%208%2F12%2F16%2F24%20ГБ-283852?style=flat-square)
![Tools](https://img.shields.io/badge/Скрипты-Windows%20%7C%20Linux%20%7C%20macOS-191D24?style=flat-square)
![License](https://img.shields.io/badge/Лицензия-BSD--2--Clause--Patent-283852?style=flat-square)

[English](README.md) · [Русский](README.ru.md) · [Релизы](https://github.com/param0/Nubia-Z60-Ultra-UEFI/releases)

</div>

---

## Что нового в v3.0

| Возможность | Статус | Подробности |
| :--- | :---: | :--- |
| **Единый образ Z60 Ultra + Leading** | Работает | Один образ для **SM8650-AB** и **SM8650-AC (Leading Version)** с автоопределением ОЗУ **8 / 12 / 16 / 24 ГБ** из живого FDT |
| **Поддержка Windows ARM** | Работает | Таблицы ACPI SM8650 (FACP, MADT, GTDT, MCFG, UFS, USB, PCIe0), инициализация PCIe0/Wi-Fi, переключение USB Host/Peripheral, KEP |
| **Зарядка и индикатор батареи** | Работает | Батарея в шапке меню, зарядка через ADSP прямо в меню, режим оффлайн-зарядки (`Зарядка` / `kmparam.mode=charger`) |
| **Загрузка с USB-флешек и Ventoy** | Работает | Запуск `\EFI\BOOT\BOOTAA64.EFI` с USB-накопителей + опциональная подмена MBR в памяти (`\EFI\bootmenu\ventoy.mbr`) |
| **Нативный тачскрин** | Работает | Goodix GT9916 (`brl-d`): питание `ldob12` 1.8 В через `CmdDbDxe` + `RpmhDxe`, AVDD 3.0 В через `GPIO28`, обмен по SPI4 через `DALTLMM` |
| **3-зонный OLED-дизайн** | Работает | Hero-плитки ОС, ряд инструментов, сервисный ряд (`Перезагрузка`, `Выключить`), навигация кнопками по порядку зон, 5 тёмных палитр |
| **Автообнаружение ОС** | Работает | Достаточно положить `.efi` или `.img` в любую папку `\EFI\<имя_ос>\` — пункт появится в меню сам |
| **ОС по умолчанию и порядок** | Работает | Настраиваются прямо в «Настройках» (`\EFI\bootmenu\settings.conf`), на главном экране виден бейдж `DEFAULT` |
| **USB Mass Storage (UFS)** | Работает | Отключён UEFI Watchdog (`SetWatchdogTimer(0)`) — можно копировать десятки ГБ без перезагрузок; исправлен повторный вход |
| **Прямой запуск Android / Recovery** | Работает | Грузит GKI v3/v4 `boot.img` и `recovery.img` прямо с ESP без перепрошивки разделов |
| **Автоустановщик (Win/Lin/Mac)** | Работает | Интерактивная разметка UFS, полный бэкап/перенос `userdata` (приложения + ключи + настройки), установка на весь диск |
| **Расширенная телеметрия** | Работает | ОЗУ, UFS LU0/LU4, свободное место на ESP, Uptime, Watchdog, статус RPMh `ldob12` и тачскрина GT9916 |

---

## Быстрый старт — Автоустановщик (Windows / Linux / macOS)

Скачайте `boot-cerro.img` из [релизов](https://github.com/param0/Nubia-Z60-Ultra-UEFI/releases) и запустите интерактивный автоустановщик из папки `tools/`:

| Система | Запуск |
| :--- | :--- |
| **Linux** | `./tools/install-cerro.sh` (или `python3 tools/install-cerro.py`) |
| **Windows** | Двойной клик по `tools\install-cerro.cmd` |
| **macOS** | Двойной клик по `tools/install-cerro.command` |

### Режимы автоустановщика

1. **Dual-Boot с полным бэкапом и переносом `userdata` (приложения, настройки, ключи)**:
   - Подключается к кастомному Recovery (AERA / TWRP / OrangeFox) по `adb`.
   - Сохраняет полный бэкап `/data` на ПК (с сохранением прав, `xattrs` и SELinux-контекстов).
   - Уменьшает `userdata` на выбранный вами объём ГБ (например `64` / `100` ГБ) и создаёт разделы `esp` (`512 МБ` FAT32) + `arch` (`ext4`).
   - Форматирует разделы, при желании сразу разворачивает образ Arch Linux ARM, копирует Android `boot.img`/`recovery.img` на ESP, синхронизирует `os_ver` и прошивает UEFI.
   - После перезагрузки вы проходите первичную настройку Android **без пароля/PIN**, возвращаетесь в Recovery и нажимаете Enter — скрипт сам перенесёт все приложения и данные на новый размер `userdata`.
2. **Dual-Boot без копирования данных (чистая установка)**:
   - Выделяет `esp` (512 МБ) + заданное количество ГБ под Arch Linux ARM с чистым вайпом `userdata`.
3. **Arch Linux ARM на весь накопитель (Full-Disk)**:
   - Отдаёт весь объём `userdata` (~230+ ГБ) под `esp` + `arch`.
4. **Только синхронизация патча и прошивка UEFI**:
   - Не трогает разделы, только обновляет `boot_a`/`boot_b`.

---

## Обновление Android ROM (без пересборки UEFI!)

Qualcomm ABL считывает поле `os_version` (версия Android + месяц патча безопасности, например `2026-12`) из заголовка `boot_a` **до** старта UEFI и запирает его в TrustZone KeyMint.

- **Другие ОС (Arch Linux, Windows ARM и т.д.)** от `os_ver` не зависят — запускаются всегда.
- **Android ROM с новым месяцем патча** (например `2027-01`): пересобирать EDK2 и ставить Linux **не нужно**! Скрипт `sync-patchlevel` за 2 секунды патчит 4 байта в готовом `boot-cerro.img` и переподписывает его встроенным AOSP `avbtool.py` + `testkey_rsa2048.pem`:

```bash
# Linux / macOS: подтянуть дату патча из нового boot.img и сразу прошить
python3 tools/sync-patchlevel.py --boot /путь/к/new_boot.img --flash

# Или указать дату патча вручную
python3 tools/sync-patchlevel.py --date 2027-01 --android 17.0.0 --flash
```

На **Windows** просто откройте `tools\sync-patchlevel.cmd`, на **macOS** — `tools/sync-patchlevel.command`.

---

## Как проще всего смонтировать ESP на разных системах

Откройте **USB-накопитель** в BootMenu и подключите телефон по USB-C. Watchdog отключён — режим работает неограниченно долго, можно копировать десятки гигабайт.

### Linux (автоматически)
```bash
./tools/mount-esp.sh            # сам найдёт ESP и смонтирует в /mnt/cerro-esp
# ... копируете файлы в /mnt/cerro-esp/EFI/<имя_ос>/ ...
./tools/mount-esp.sh --unmount  # ОБЯЗАТЕЛЬНО перед выходом из Mass Storage на телефоне!
```
Вручную: `lsblk -f` → `sudo mount /dev/sdX13 /mnt` → после копирования `sync && sudo umount /mnt`.

### Windows (автоматически)
Правый клик по **`tools\mount-esp.cmd`** → **Запуск от имени администратора**:
- Покажет USB-диск телефона, назначит букву `Z:` разделу ESP (обычно раздел 13, 512 МБ FAT32) и откроет Проводник.
- После копирования нажмите любую клавишу в окне скрипта (буква безопасно открепится) и нажмите **«Безопасное извлечение устройства»** в трее Windows перед выходом на телефоне.

### macOS (автоматически)
Двойной клик по **`tools/mount-esp.command`**:
- Покажет внешние диски (`diskutil list external`), смонтирует ESP и откроет Finder.
- После копирования нажмите Enter — скрипт выполнит `sync && diskutil unmount`.

### Структура раздела ESP
```text
/EFI/
├── android/boot.img          # Android GKI boot.img (грузится напрямую из UEFI)
├── recovery/recovery.img     # Кастомное Recovery (AERA / TWRP)
├── linux/grubaa64.efi        # Arch Linux ARM / GRUB / systemd-boot
├── windows/bootmgfw.efi      # Опционально: Windows ARM64
├── <своя_ос>/*.efi|.img      # Любая своя ОС — подхватится в меню автоматически!
└── bootmenu/
    ├── settings.conf         # ОС по умолчанию, порядок загрузки, палитра, язык, таймер
    └── icons/*.png           # Опционально: свои PNG-иконки
```

---

## Управление

- **Тачскрин (Goodix GT9916)**: 1-й тап выделяет плитку, 2-й запускает (защищает от случайного нажатия на EDL/Recovery).
- **Кнопки**: `Громкость +/-` навигация, `Питание` выбор/подтверждение.
