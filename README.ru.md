<a href="https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=ru"><img src="assets/banner.jpg" width="100%" alt="EDK2 UEFI и меню загрузки для nubia Z60 Ultra"></a>

# EDK2 UEFI и меню загрузки для nubia Z60 Ultra

Единый образ EDK2 UEFI v3.0.0 для nubia Z60 Ultra (SM8650-AB) и Leading Version (SM8650-AC): динамическая память 8/12/16/24 ГБ, сенсорное OLED-меню загрузки, запуск Android, Arch Linux ARM, Windows 11 и флешек по USB-C.

**[Скачать релиз](../../releases/latest)** &nbsp;·&nbsp; **[Попробовать установщик в браузере](https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=ru#install)** &nbsp;·&nbsp; [Страница проекта](https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=ru) &nbsp;·&nbsp; [In English](README.md)

## Что работает

<a href="https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=ru#works"><picture><source media="(prefers-color-scheme: dark)" srcset="assets/status-ru-dark.svg"><img src="assets/status-ru-light.svg" width="100%" alt="EDK2 UEFI и меню загрузки для nubia Z60 Ultra"></picture></a>

Яркая плитка работает, с рамкой — частично, серая — пока нет. На [странице проекта](https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=ru#works) плитки можно нажимать, а ниже те же подробности списком:

<details>
<summary><b>Подробный список возможностей</b></summary>
<br>

- **Z60U + Leading**. Один образ для SM8650-AB и SM8650-AC: объём ОЗУ определяется динамически из FDT загрузчика ABL.
- **Сенсорное меню**. Нативный драйвер тачскрина по RPMh + SPI4, 3-зонная OLED-разметка, кнопки громкости и 5 тёмных тем.
- **Windows 11 ARM**. Полные таблицы SM8650 ACPI (FACP, MADT, GTDT, MCFG, UFS, USB, PCIe0) для запуска Windows 11 26H2.
- **Загрузка с USB**. Загрузка \EFI\BOOT\BOOTAA64.EFI прямо с USB-C флешек, включая поддержку Ventoy.
- **USB Mass Storage**. Телефон подключается к компьютеру как флешка с отключённым watchdog — можно копировать десятки гигабайт.
- **Зарядка в меню**. Индикатор заряда в шапке, активная зарядка внутри меню и режим офлайн-зарядки.
- **Любые ОС**. Положите любой .efi или Android boot.img в папку на ESP — меню найдёт систему автоматически.
- **Патч Android**. Синхронизация os_version / Security Patch Level после обновлений Android без пересборки EDK2.

</details>

## Установка через браузер (Windows / Linux / macOS)

Меню загрузки ставится поверх boot с автоматической резервной копией и синхронизацией патча безопасности Android.

1. Скачайте [архив репозитория](https://github.com/param0/Nubia-Z60-Ultra-UEFI/archive/refs/heads/main.zip) и распакуйте его целиком.
2. Запустите `install.cmd` в Windows (Python и `adb`/`fastboot` скачаются сами, если их нет), `./install.sh` в Linux или `install.command` в macOS.
3. Откроется мастер в браузере: он найдёт телефон, сам скачает последний релиз, проверит контрольные суммы и проведёт установку по шагам.

1. **Подключите телефон в Recovery.** Загрузите телефон в AERA, TWRP или OrangeFox и подключите кабелем к ПК.
2. **Запустите автоустановщик.** Откройте <code>install.cmd</code> (Windows), <code>./install.sh</code> (Linux) или <code>install.command</code> (macOS).
3. **Обновите UEFI в один клик.** Выберите «Установить или обновить UEFI v3.0»: исходный boot Android сохранится, а меню загрузки появится при следующем включении.

<details>
<summary><b>Запуск из командной строки (без браузера)</b></summary>
<br>

```sh
./install.sh --console
```

Все параметры покажет `./install.sh --help`.

</details>

<details>
<summary><b>Инструменты в репозитории</b></summary>
<br>

- `install.cmd` / `install.sh` / `install.command` — автоустановщик в браузере.
- `tools/sync-patchlevel.py` — перенос патча безопасности Android в заголовок UEFI за 2 секунды.
- `tools/mount-esp.{cmd,sh,command}` — быстрое монтирование ESP через USB Mass Storage.
- `build.sh` и `edk2-msm-cerro/` — сборка EDK2 и BootMenu из исходников.

</details>

## Частые вопросы

<details>
<summary><b>После обновления Android пропало меню загрузки — что делать?</b></summary>
<br>

Обновление Android записывает свой boot поверх UEFI. Подключите телефон, откройте установщик и выберите «Установить или обновить UEFI v3.0» — данные и остальные ОС не пострадают.

</details>

<details>
<summary><b>Подходит ли один образ для обычной Z60 Ultra и Leading Version?</b></summary>
<br>

Да, начиная с v3.0.0 единый образ <code>boot-uefi-cerro.img</code> автоматически определяет платформу и объём ОЗУ (8/12/16/24 ГБ).

</details>

<details>
<summary><b>Как смонтировать раздел ESP на компьютере?</b></summary>
<br>

Нажмите USB Mass Storage в меню UEFI, подключите кабель и запустите <code>tools/mount-esp.cmd</code> (Windows), <code>tools/mount-esp.sh</code> (Linux) или <code>tools/mount-esp.command</code> (macOS).

</details>

---

Другие проекты для nubia Z60 Ultra (`cerro`): [Windows 11](https://github.com/param0/Nubia-Z60-Ultra-Windows) · [Arch Linux ARM](https://github.com/param0/Nubia-Z60-Ultra-ArchLinuxARM) · [Infinity X 17](https://github.com/param0/infinity-x-cerro) · [uwuAOSP 17](https://github.com/param0/uwuaosp-cerro) · [AERA Recovery](https://github.com/param0/aera-cerro-build)
