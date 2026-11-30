# Документация

[План развития](ROADMAP_RU.md) — этапы, что сделано и что дальше.

## Прошивка и её изменения — [firmware/](firmware/)

| Документ | О чём |
|---|---|
| [CUT_RU.md](firmware/CUT_RU.md) | Основная прошивка CUT: что убрано и переделано, строка состояния, шрифт со сглаживанием, окна под заголовком |
| [CUT_CANDIDATES_RU.md](firmware/CUT_CANDIDATES_RU.md) | Исходный список того, что можно вырезать, с оценками |
| [ICONS_RU.md](firmware/ICONS_RU.md) | Иконки и картинки прошивки, редактор иконок |
| [FONTS_RU.md](firmware/FONTS_RU.md) | Встроенные шрифты: где лежат, как устроены, как заменить |
| [FONT_PATCH_RU.md](firmware/FONT_PATCH_RU.md) | Замена шрифта прошивки (первый вариант — Arial Narrow) |
| [CLOCK_DIGITS_RU.md](firmware/CLOCK_DIGITS_RU.md) | Цифры часов: формат ABMP, прозрачность, белые часы |
| [MEMORY_RU.md](firmware/MEMORY_RU.md) | Память: кучи RAM, место во флеше |
| [SECRET_CODES_RU.md](firmware/SECRET_CODES_RU.md) | Сервисные коды (`*#06#`, инженерное меню и другие) |

## Свой код в телефоне — [apps/](apps/)

| Документ | О чём |
|---|---|
| [SD_APPS_RU.md](apps/SD_APPS_RU.md) | Программы с карты памяти: загрузчик, форматы GO1V и GO1N, API |
| [BT_NET_RU.md](apps/BT_NET_RU.md) | Интернет через Bluetooth и ПК |
| [BT_SPP_RU.md](apps/BT_SPP_RU.md) | Клиент SPP в прошивке: первый шаг к интернету через Bluetooth |
| [FIRST_PATCH_RU.md](apps/FIRST_PATCH_RU.md) | Первый нативный патч: перехват клавиши и метка в RAM |
| [NATIVE_GRAPHICS_RU.md](apps/NATIVE_GRAPHICS_RU.md) | Вывод на экран из своего кода («B220 MOD») |
| [NATIVE_GAME_RU.md](apps/NATIVE_GAME_RU.md) | Своя игра на C вместо Сокобана («Поймай!»), на ней стоит загрузчик |
| [BROWSER_RU.md](apps/BROWSER_RU.md) | Цели браузера с HTML и CSS |

Браузер и Java-машина живут в своих репозиториях:
[klavisch-browser](https://github.com/mathyber/klavisch-browser),
[klavisch-java](https://github.com/mathyber/klavisch-java).

## Эмулятор — [emulator/](emulator/)

| Документ | О чём |
|---|---|
| [EMULATION_RU.md](emulator/EMULATION_RU.md) | Как устроен эмулятор: процессор, устройства, время |
| [EMULATION_PROGRESS_RU.md](emulator/EMULATION_PROGRESS_RU.md) | Путь до интерфейса: DSP, прерывания, запуск MMI |
| [BUTTONS_RU.md](emulator/BUTTONS_RU.md) | Кнопки телефона в эмуляторе |
| [DEBUGGER_RU.md](emulator/DEBUGGER_RU.md) | Выбор образа прошивки и отладчик |
| [SNAPSHOTS_RU.md](emulator/SNAPSHOTS_RU.md) | Снимки состояния: сохранить и продолжить |
| [SD_CARD_RU.md](emulator/SD_CARD_RU.md) | Карта памяти |
| [JPEG_PLANAR_RU.md](emulator/JPEG_PLANAR_RU.md) | JPEG с карты: Y/CbCr и прерывания декодера |
| [JPEG_PROGRESS_RU.md](emulator/JPEG_PROGRESS_RU.md) | Домашний экран, JPEG и ускорение |
| [DISPLAY_FIX_RU.md](emulator/DISPLAY_FIX_RU.md) | Сдвиг экрана при выборе фона |
| [NETWORK_EMULATION_RU.md](emulator/NETWORK_EMULATION_RU.md) | Варианты подключения эмулятора к интернету |
| [INTERNET_RU.md](emulator/INTERNET_RU.md) | Настоящий интернет в эмуляторе |
| [LOCAL_HTTP_RU.md](emulator/LOCAL_HTTP_RU.md) | Локальная HTTP-страница для тестов |

## Исследование — [research/](research/)

| Документ | О чём |
|---|---|
| [RESEARCH_RU.md](research/RESEARCH_RU.md) | Подробный разбор прошивки и путь к своему коду |
| [DECOMPILATION_RU.md](research/DECOMPILATION_RU.md) | Ghidra и C-подобный псевдокод |
| [SPREADTRUM_RU.md](research/SPREADTRUM_RU.md) | Платформа Spreadtrum MOCOR и открытые материалы |
