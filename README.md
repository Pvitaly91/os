# OS · модульна система для x86 BIOS

Ядро стартує із системного FAT32, монтує диски, завантажує драйвери й запускає окремий текстовий робочий стіл у режимі VGA 80×25. Графічна оболонка відкривається за F9. [Структура модулів, інтерфейси та перенесення на ARM](docs/modules.md).

> Системні модулі використовують ABI v34. Текстові API — CONIO 1.0 і TUI 1.0. Графічні API — User GDI 3.0 / User GUI 3.0 / backends GDI 2.0 та GUI 2.0. Для переходу з попередньої версії потрібна одна повна збірка. Готові пари попередніх версій залишаються у своїх каталогах.

[Менеджер фізичної пам’яті](docs/memory.md) отримує карту RAM від BIOS і виділяє блоки по 4 КіБ. **F8** у Files відкриває Settings зі статистикою RAM. Кожен запуск програми отримує окремий стек.

[Virtual Memory Manager](docs/virtual-memory.md) вмикає сторінкову пам’ять IA-32, окремий CR3 кожної задачі, захищені від запису області коду та невідображені guard-сторінки. [User Mode](docs/user-mode.md) (Ring 3) працює для всіх модулів із роллю Program, включно з DESKTOP.APP, SHELL.APP, SETTINGS.APP та TASKBAR.APP. [System Call Manager](docs/syscalls.md) (syscall ABI 27) надає перевірені виклики для пам’яті, файлів, введення, графіки, пристроїв і задач. Драйвери залишаються в Ring 0.

[Диспетчер задач](docs/task-manager.md) доступний у Settings через **F1** або **Tasks**. Він показує CPU і RAM процесів та системи, має фільтри Applications/System/All, вибір процесу, підтвердження завершення та автоматичне оновлення. Worker, CPU і Probe залишаються в C:\OS\Tools (F4 у текстовому Desktop). [Планувальник Round Robin](docs/tasks.md) використовує IRQ0 PIT для витіснення програм за квантом у два такти (близько 20 мс).

[Менеджер переривань](docs/interrupts.md) обслуговує системний таймер, клавіатуру й мишу. Коли введення немає, процесор чекає в HLT. Рядок **IRQ** у Settings показує лічильники на момент перемальовування.

[User Mode Window API](docs/user-windows.md) дає процесу Ring 3 власне вікно, чергу подій та передавання пікселів через Shared Memory. Щоб перевірити Sketch, натисніть **F9**, відкрийте **Files** і натисніть **F1**. Малюйте лівою кнопкою миші, **C** очищує полотно. За **F12** можна повернутися до Files і запустити ще один екземпляр.

[Files та Editor у Ring 3](docs/user-documents.md) — один виконуваний модуль Editor для текстового і графічного UI, приватні адресні простори, обмежені файлові та віконні системні виклики, незалежний запуск графічного Editor.

[User Mode Library Manager](docs/user-libraries.md) завантажує CONIO.LIB та TUI.LIB для Ring 3 із системного диска, ділить сторінки коду між процесами і створює приватні сторінки стану. Files та Editor більше не містять статичних копій цих бібліотек. У SYSCALL.APP натисніть **L** для перевірки завантаження, ізоляції та апаратного захисту коду.

[System UI у Ring 3](docs/user-system-ui.md) — текстовий Desktop і Settings використовують динамічні CONIO/TUI; графічний Shell малює через перевірені системні виклики без завантаження текстових бібліотек. Ядро керує життєвим циклом програм, відеорежимом і доступом до пристроїв.

[Taskbar Service у Ring 3](docs/user-taskbar.md) — єдиний службовий процес графічної сесії. Через обмежений синхронний IPC він повертає команди малювання панелі/рамки або результат hit-test. Між запитами чекає в WaitingPanel; після повернення до текстового режиму звільняє ресурси. Звичайні програми не можуть його запустити або використовувати службові IPC-виклики.

[User Mode GDI](docs/user-gdi.md) — GDI.LIB виконується в Ring 3, динамічно завантажується графічними клієнтами; малює у власний XRGB8888-буфер або через контрольовані графічні запити. Window Manager та драйвер залишаються у Ring 0. Boot-ліміт ядра — 128 КіБ.

[User Mode GUI](docs/user-gui.md) — GUI.LIB завантажується в Ring 3, спільний read-only код і приватний стан. Кнопки та діалоги Files/Editor, обробка введення й редагування полів виконуються в процесі клієнта; ядро перевіряє геометрію й компонує вікна. У текстовому режимі GUI не завантажується.

[Display Server](docs/display-server.md) — DISPLAY.APP є окремим процесом Ring 3. Розраховує видимі ділянки кешованих вікон та план blit; ядро перевіряє весь план і копіює пікселі через драйвер. Завантажується лише на першій реальній композиції; для прямого режиму та тексту не виділяється пам'ять сервера.

[Window Manager Ring 3](docs/window-manager-ring3.md) — WINMGR.APP: окремий системний процес, який приймає рішення про розташування, фокус, маршрутизацію натискань, переміщення, масштабування та максимізацію кешованих вікон. Ядро володіє реєстром, перевіряє рішення та застосовує їх. Прямий малопам'ятний режим використовує локальну політику.

## Запуск у Windows

У корені проєкту двічі натисніть **run.cmd** або виконайте в PowerShell

```powershell
.\run.cmd
```

Сценарій готує збірку за відсутності готової й відкриває QEMU SDL. Якщо системна збірка вже підготовлена, `.\run.cmd -NoBuild` використовує її без компіляції. Старий `build\guest` і пари попередніх версій не використовуються. Для завершення натисніть **F10** і дочекайтеся виходу QEMU.

Кожна повна збірка має окрему папку `build\system-<id>`. Сценарій вибирає останню успішно підготовлену за часом `modules.ok` з позначкою `OS-MODULES-v33-layout3`. Повторне відкриття використовує ті самі `disks\C.img` та `disks\D.img`. Журнали віконного запуску зберігаються як `disks\serial-<id>.log`. Явна повторна збірка створює іншу пару, залишаючи попередню на місці. Не запускайте дві VM з однією парою одночасно.

| Том у гостьовій ОС | Пристрій | Образ | Формат |
| --- | --- | --- | --- |
| `C:\` | primary master, IDE 0 | `C.img`, 128 МіБ | FAT32, системний |
| `D:\` | primary slave, IDE 1 | `D.img`, 256 МіБ | exFAT, дані |
| Відновлення через `-Iso` | secondary master, IDE 2 | `guest\os.iso`, лише читання | ISO 9660, El Torito |

У каталозі `C:\OS` лежать плоске ядро `kernel.bin`, відомості про збірку `version.txt`, драйвери у `Drivers`, бібліотеки `conio.lib`, `tui.lib`, `gdi.lib` і `gui.lib` у `Libs` та користувацькі програми в `Apps`, системні компоненти в `System`, діагностичні програми в `Tools`. Див. [Структура системного каталогу](docs/system-layout.md). Файл версії містить час UTC, профіль, розміри модулів і SHA-256 ядра. Завантажувальні сектори не потребують каталогу BOOT. Початкові `HELLO.TXT` і `Привіт.txt` залишаються в корені. [File and directory name conventions](docs/filename-case.md).

У списку каталогу видно повний розмір файла у байтах та прапорці H (прихований), S (системний), R (лише читання), A (архівний). Видно всі ці записи. Менеджер дозволяє F5 із системної папки та блокує F6 (вставлення) у неї, редагування й F7 у ній. Це захист від випадкової зміни, а не розмежування прав. Не підміняйте образи, позначку `.os-pair` чи їхні каталоги посиланнями. Робочих `work\disks` і старих `fresh-*` цей профіль не відкриває.

## Synchronization Manager

[Synchronization Manager](docs/synchronization.md) підтримує Mutex, Semaphore, AutoEvent та ManualEvent з FIFO очікуванням, дозволами, тайм-аутами й автоматичним очищенням задач. Задача в WaitingSync не отримує квантів CPU до завершення очікування. У SYSCALL.APP натисніть **S** для перевірки синхронізації двох Ring 3 задач і спільного лічильника, **W** для запуску фонової задачі з нескінченним очікуванням, **F10** для завершення сеансу та перевірки її пробудження.

## Shared Memory Manager

[Shared Memory Manager](docs/shared-memory.md) дозволяє відображати однакові фізичні сторінки в кількох незалежних задачах за дозволом власника. До 8 об’єктів по 8 МіБ мінус одна guard-сторінка; метадані виділяються на запит. У SYSCALL.APP F7 перевіряє спільний буфер, F8 — апаратний захист read-only, F9 — автоматичне очищення після виходу власника, коли одержувач продовжує працювати.

Для збірки та QEMU на іншому диску підтримується `-BuildRoot <існуюча папка>`; без параметра використовується `build` у проєкті.

## Interprocess Communication

[IPC Manager](docs/ipc.md) надає незалежним задачам іменовані скриньки, невеликі FIFO-повідомлення, блокувальне очікування та очищення після завершення. Весь IPC використовує одну сторінку RAM (4 КіБ), тільки коли є відкриті скриньки. У SYSCALL.APP: F4 — тест IPC, F5 — запустити службу IPC.APP з блокувальним очікуванням, F6 — контрольована перевірка ізоляції збою IPC.APP. На решту програм права IPC не поширено автоматично.

## System Call Manager

Запустіть SYSCALL.APP з текстового робочого столу (F4 → End → Up → Enter) або клавішею F4 на графічному робочому столі. Програма виконується з CPL 3. F2 явно запускає тест запису на D: із прибиранням створених записів, F3 запускає WORKER.APP, Esc повертає до оболонки. F10 завершує сеанс. Див. [контракт викликів](docs/syscalls.md).

Для тестів на іншому диску можна передати існуючу папку: `.\run.cmd -Test -NoBuild -TestRoot 'C:\Users\admin\AppData\Local\Temp'`. Тестові образи окремі від робочих.

## Текстовий робочий стіл

DESKTOP.APP і SHELL.APP відображають один звичайний каталог C:\Desktop з файлами, папками та ярликами .LNK. F4 у текстовій оболонці відкриває TOOLS, F5 оновлює список, F7 відкриває папку робочого столу у Files, F9 перемикає режим, F10 вимикає OS. Докладніше: [Desktop folder and shortcuts](docs/desktop-folder.md).

FILES.APP — самостійна програма, запускається вибором File manager. EDITOR.APP також запускається окремо; введіть абсолютний шлях до існуючого UTF-8 файла (поточна клавіатура US ASCII) або відкрийте файл із менеджера через F4. SETTINGS.APP відкриває налаштування. SHELL.APP запускається через F9, DESKTOP.APP — під час запуску текстового інтерфейсу. TASKBAR.APP, DISPLAY.APP та WINMGR.APP завантажуються системою. Діагностичні програми доступні окремо через F4. Незареєстровані .APP не відображаються в меню запуску. Нові компоненти додаються до реєстру модулів та перевіряються завантажувачем, довільні EXE не підтримуються. Список не має фіксованого числа рядків програм і підтримує прокручування.

## Файловий менеджер

Початковий екран програми FILES.APP **Drives** показує змонтовані томи, їхні файлові системи, загальний та вільний обсяг у МіБ. Системний том C: має позначку System. Відсутні диски не створюють порожніх панелей. Якщо змонтований том повертає помилку під час запиту місця, він відображається зі статусом Unavailable. Enter відкриває диск або каталог, Backspace підіймається на рівень вище, від кореня диска повертається до Drives. Повернення з каталогу відновлює вибір цього каталогу. Імена файлів отримують ширше поле, розмір не обрізається до 32-бітного числа.

Ядро надає менеджеру маску змонтованих літер A–Z. Платформа x86 на цьому етапі підключає тільки два наявні IDE-пристрої C та D; новий список не додає драйвери, розділи чи підтримку гарячого підключення. Віртуальний список томів не є шляхом FatFs. Окремо перевірено 26 логічних томів через підставний API у хостовому тесті.

F5 зберігає шлях вибраного файла у буфері сеансу без запису даних. Перейдіть у потрібний каталог, потім натисніть F6. Вставлення в список Drives неприпустиме; на тому ж шляху файл не перезаписується. Підтвердження заміни залишається обов'язковим. Буфер доступний після переходів між програмами до завершення сеансу; F5 на іншому файлі замінює запис. Підтримується копіювання одного файла, без рекурсивного копіювання каталогів.

## Робочий стіл

Натисніть **F9** у файловому менеджері. На QEMU Standard VGA початковий режим **800×600, 32 біти**. Клавіша **F6** циклічно перемикає 800×600 → 1024×768 → 640×480 → 320×200 → 800×600. Праворуч на панелі видно поточну роздільну здатність і глибину кольору. Перші три режими використовують лінійний framebuffer XRGB8888. Резервний VGA 320×200 використовує 256 кольорів. Якщо лінійний framebuffer недоступний, оболонка працює в резервному режимі.

У режимах **640×480, 800×600 та 1024×768** відкрийте **Files**. Лівою кнопкою миші перетягніть заголовок, щоб перемістити вікно, або будь-яку з чотирьох меж чи кутів, щоб змінити розмір. **F11** або кнопка біля X розгортає вікно та відновлює попередній розмір. Позиція й розмір Files та Editor зберігаються окремо до зміни роздільної здатності або завершення сеансу.

Один клік вибирає рядок. **Enter / Open** відкриває каталог або передає вибраний файл у **EDITOR.APP**. **F4 / Edit** також відкриває редактор, **F3 / View** запускає його для читання. Після запуску з графічного Files редактор має графічне вікно. Клік у тексті переносить курсор, **F2 / Save** зберігає зміни. **Esc** або **X** повертає до файлів із підтвердженням за наявності незбережених змін. Вибір **Editor** безпосередньо на будь-якому робочому столі запускає той самий модуль із текстовим інтерфейсом. Графічна оболонка при цьому зберігає вибрану роздільну здатність.

**All drives** показує змонтовані диски. Системні й приховані файли видно, захист `C:\OS` від запису збережено. Налаштування та резервний режим 320×200 використовують текстове представлення. У 320×200 клавіші F11 і F12 переміщують видиму частину консолі. **F8 → 4** змінює відеорежим наступного входу в оболонку. **Esc** або **F9** на графічному робочому столі повертає у текстовий режим. Зміна розміру вікна QEMU у Windows не перемикає режим гостя.

[Архітектура піксельних вікон](docs/gui.md).

## Клавіатура

| Клавіша | Дія |
| --- | --- |
| ↑, ↓ | Змінити вибраний запис або сторінку перегляду |
| Home, End, PgUp, PgDn | На робочому столі й у менеджері перейти до краю списку або на сторінку вгору чи вниз |
| Tab, Enter | У діалозі змінити вибрану кнопку та виконати її дію. Для заміни файла й скидання змін початковий вибір — Cancel |
| Enter, Backspace | Відкрити диск, каталог чи файл; перейти до батьківського каталогу або списку дисків |
| F2 | Побачити повний шлях з точними байтами UTF-8 у записі `~HH` |
| F3, Esc | Переглянути текст, закрити перегляд; Esc з менеджера повертає до робочого столу |
| F4 | Відкрити вибраний текстовий файл у редакторі. F2 зберігає, Esc закриває |
| F5 | Позначити вибраний файл для копіювання (помістити його шлях у буфер) |
| Y, N, Esc | Підтвердити або скасувати заміну. F2 у запиті показує місце призначення |
| F6 | У менеджері вставити файл у поточний каталог; на робочому столі перемкнути відеорежим |
| F7, Enter | Увести назву нової папки й підтвердити. ←, →, Home, End рухають курсор, Backspace і Delete видаляють символи, Esc скасовує введення |
| F8 | Відкрити налаштування поточного сеансу. Стрілки й Enter вибирають та змінюють опцію. Клавіша 4 змінює відеорежим |
| F9 | Відкрити графічну оболонку. Стрілки й Enter або миша вибирають програму. Esc з графічного робочого столу повертає до текстового робочого столу |
| F11 | Розгорнути графічне вікно чи відновити його попередній розмір |
| F10 | Скинути кеш підключених дисків і вимкнути VM |

**Перший приклад.** На текстовому робочому столі відкрийте FILES.APP через Enter. На екрані Drives виберіть C: і натисніть Enter. Виберіть HELLO.TXT, натисніть F5. Натисніть Backspace, виберіть D: і Enter. Натисніть F7, введіть out та Enter, відкрийте створену папку через Enter. Натисніть F6, щоб скопіювати файл, і F3 для перегляду. Завершіть через F10, перезапустіть ОС та відкрийте D:\out.

VGA 80×25 має гліфи ASCII та кирилиці, зокрема українські літери. У назвах невідомі байти й символ `~` кодуються як `~HH`. Знак `>` у кінці поля вказує на скорочення. Вибір використовує номер запису й початковий UTF-8. Для схожих назв перевіряйте F2. У F3 непідтримувані символи показуються крапками. Введення F7 поки має розкладку US ASCII і межу 64 символи. Файловий API приймає UTF-8.

## Залежності

- Windows x64, Windows PowerShell 5.1 або PowerShell 7, Visual Studio 2022 із компонентами Desktop development with C++, MSVC v143 x64/x86, MASM, Windows SDK та CMake 3.20 або новішою версією. Сценарій знаходить Visual Studio через `vswhere.exe`. Збірку перевірено з CMake 3.29.5.
- QEMU для Windows з `qemu-system-i386.exe`, TCG, SDL, SeaBIOS і VGA BIOS. Пошук спочатку в `.tools\qemu`, далі в PATH і `Program Files\qemu`. Перевірено QEMU 11.2.0. У цьому робочому каталозі вже є локальна копія.
- Для відтворення локального комплекту QEMU на іншому ПК збережіть [пакет 20261218](https://qemu.weilnetz.de/w64/qemu-w64-setup-20261218.exe) у Завантаження та виконайте `.\tools\prepare-qemu.ps1`. Він перевіряє [SHA-512](https://qemu.weilnetz.de/w64/qemu-w64-setup-20261218.sha512) і розпаковує потрібні файли через 7-Zip без запуску інсталятора. Якщо потрібно, передайте `-Archive` і `-SevenZip` з повними шляхами. Наявний каталог не замінюється.
- FatFs уже є в [third_party/fatfs](third_party/fatfs/README.md). Після підготовки інструментів мережа для збірки й тестів не потрібна.

## Збірка та перевірка

Команди розраховані на дозволене середовище Windows із готовими залежностями.

```powershell
# Нова окрема збірка, CTest для x64 та Win32, ядро, модулі, ISO і системна пара
.\tools\build.ps1 -Test32

# Лише хостовий стенд x64 з CTest
.\tools\build.ps1 -HostOnly

# Повторний запуск тієї самої готової системної пари з HDD
.\run.cmd -NoBuild

# Нова незалежна пара fresh-<id> у папці збірки, без старту VM
.\run.cmd -Fresh -NoBuild

# Запуск з іншим обсягом RAM у МіБ (типово 64)
.\run.cmd -NoBuild -RamMiB 8

# Приймання на окремих копіях, перевірка HDD та наявного ISO
.\run.cmd -Test -NoBuild

# Ядро з ISO, драйвери та програми з відповідного системного C.img
.\run.cmd -Iso -NoBuild
```

Без `-NoBuild` сценарій може підготувати відсутню збірку. Для оновлення коду запустіть збірку явно. `-GuestOnly` передбачає наявність нових хостових інструментів із `modules-host.ok`. Збірка `-IdeTrace` має окрему позначку `modules-trace.ok` і вибирається лише явним `-IdeTrace` під час запуску. Для повторного CTest вибирайте саме відповідний `build\system-<id>\x64` або `Win32`.

У `accept-<id>\disks` зберігаються COM1, QMP, VGA і `acceptance.log` чотирьох основних стартів і перевірок пам’яті з 2, 3, 8 та 128 МіБ RAM. Для перевірки 128 МіБ потрібен ISO. Під `seed` лежать окремі копії `missing`, `no-manager`, `no-editor`, `no-conio`, `no-tui` і `pages` для перевірок без ядра, без менеджера, без редактора, без кожної з двох текстових бібліотек, а також переходів між програмами, довгих імен і збереження через редактор. Для приймання потрібно щонайменше 3 ГіБ вільного місця.

[Будова завантаження та межі](docs/architecture.md) · [Історичні результати ISO від 24.12.2026](docs/verification.md)



## Текстовий інтерфейс

[CONIO.LIB 1.0](docs/conio.md) надає DOS-подібні операції з текстом, кольорами, курсором та вводом. [TUI.LIB 1.0](docs/tui.md) використовує їх для спільних елементів інтерфейсу. Обидві бібліотеки завантажуються з `C:\OS\LIBS` до запуску текстового робочого столу.

Списки програм, дисків і файлів мають спільну навігацію. Менеджер показує смугу вільного місця. Діалоги створення папки, відкриття файла, заміни та скидання змін мають однакові кнопки. У графічному вікні їх можна натиснути мишею. У VGA 80×25 достатньо клавіатури. Палітра збережена.

[Application Manager](docs/applications.md) — незалежний запуск Ring 3, PID, копіювання аргументів, статус завершення, очікування й від'єднання. FILEINFO.APP запускається з Desktop без його закриття; у SYSCALL.APP: A (перевірки), O (завершення програми-запускача).

[Window Manager](docs/windows.md) — незалежні графічні вікна, фокус, переміщення й зміна розміру мишею, згорнення/відновлення, F12 для перемикання вікон. Files і графічний Editor мають окремі задачі.

[Unified Window Surface API](docs/unified-window-surface.md) — спільні клієнтські поверхні Ring 3, оновлення змінених ділянок та режим малої RAM.

[Zero-Copy Surface Compositor](docs/zero-copy-compositor.md) — direct client-source composition from Shared Memory; legacy retained chrome and low-RAM fallback.

[System Surface API](docs/system-surfaces.md) — SHELL.APP and TASKBAR.APP use isolated desktop and panel Shared Memory regions; native window taskbar rendered in Ring 3.

[System integration and API stabilization](docs/integration-stabilization.md) - v33 integration r1, initial ABI stabilization, service failure recovery and compatibility regression suite.


[Оновлення шрифту, іконок та багатовіконності (ABI 20)](docs/ui-capacity.md)

[Persistent Settings](docs/settings-persistence.md) - automatic configuration in C:\OS\CONFIGS, release defaults from configs/SETTINGS.CFG (1600x900x32 graphical startup), text/graphical startup and MiB memory presentation (syscall ABI 27).

[Clipboard Manager](docs/clipboard-manager.md) - on-demand Ring 3 clipboard service, UTF-8 text and file-path snapshots, IPC/Shared Memory transport (syscall ABI 25).

[Clipboard.lib](docs/clipboard-library.md) - reusable Ring 3 Clipboard API, shared text/file-list snapshots, change notifications and isolated IPC replies (syscall ABI 26).

[Clipboard history, formats and final integration](docs/clipboard-final.md) - Clipboard ABI 2, bounded history, typed data, composable menu extensions and regression results.

[File Operations Manager](docs/file-operations.md) - on-demand Ring 3 copy/move job service, bounded transfers, progress, pause/cancel, conflict handling and clipboard integration (syscall ABI 27).

[Context Menu API](docs/context-menu.md) - reusable Ring 3 popup menus, command IDs, keyboard/mouse routing and Clipboard/FileOps adapters (User GUI ABI 3).

[File selection and Clipboard integration](docs/file-selection.md) - multiple file and folder selection in Files and Desktop, Ctrl/Shift selection, group Clipboard/FileOps commands, retained desktop focus (module ABI 35, syscall ABI 28).

[Recursive File Operations](docs/recursive-file-operations.md) - memory-bounded dynamic job queue, asynchronous directory planning, byte totals, safe recursive Copy/Move and explicit Keep both.

[File Transfer Manager](docs/file-transfer-manager.md) - independent Ring 3 queue UI, interactive conflicts, transfer speeds and ETA, pause/resume/cancel and next-quantum prioritization.

[Delete / Rename / Recycle Bin Manager](docs/recycle-bin-manager.md) - graphical mutation commands, persistent per-volume recycle store, safe restore and queued recursive deletion.

[Undo / Redo Manager](docs/undo-redo-manager.md) - shared Ring 3 filesystem history, conflict-guarded asynchronous replay, Files/Desktop shortcuts and Transfer History view.

[Drag & Drop API](docs/drag-drop-api.md) - shared window routing and isolated file snapshots, multi-file copy/move/link operations with FILEOPS history and native drop targets.

[File Properties API](docs/file-properties-api.md) - shared modal file/folder/shortcut/module metadata, asynchronous folder scan, version-guarded shortcut target editing.

[File Search API](docs/file-search-api.md) - cancellable incremental Ring 3 search, Search.app and standard file dialog integration without persistent indexing.

[Application Management API](docs/application-registry.md) - persistent portable application registry, metadata, Start launcher, shortcuts and default file associations.

[Device Manager](docs/device-manager.md) - boot hardware inventory, PCI discovery, driver status and read-only Ring 3 Settings provider (syscall ABI 29).

[Driver Manager](docs/driver-manager.md) - registered resident drivers, hardware matching, boot policy and Ring 3 management UI (syscall ABI 30).

[Dynamic Kernel and Module Loading](docs/dynamic-loader.md) - verified high-memory boot, actual-size kernel reservation, relocatable resident drivers and libraries (module ABI 36, syscall ABI 30).

[Plug & Play Manager](docs/plug-and-play.md) - bounded live PCI discovery, coalesced changes, Ring 3 inventory API, safe optional driver binding on assigned resources and removal (module ABI 37, syscall ABI 31).

[USB Controller API](docs/usb-controller-api.md) - versioned Ring 0 host controller contract, dynamic controller/device/endpoint and asynchronous transfer lifecycle, UHCI/OHCI/EHCI/xHCI PCI identification and PnP integration (USB host ABI 2; UHCI, OHCI, EHCI and xHCI backends now available).

[UHCI Driver](docs/uhci-driver.md) - resident USB 1.x PCI host controller driver, actual DMA control transfers, root-device descriptor discovery, resource-aware hotplug and verified clean shutdown.

[OHCI Driver](docs/ohci-driver.md) - independent MMIO USB 1.x controller, DMA control transfers, shared USB packet logic and simultaneous UHCI/OHCI operation.

[EHCI Driver](docs/ehci-driver.md) - independent high-speed USB 2.0 controller, real control, bulk and interrupt DMA transactions in QEMU, PCI hotplug and coexistence with UHCI/OHCI.

[xHCI Driver](docs/xhci-driver.md) - independent USB 2.0/3.x root host, controller-native addressing and DMA rings, QEMU SuperSpeed bulk and high-speed interrupt transfers, PCI hotplug.

[USB Hub Manager](docs/usb-hub-manager.md) - common USB topology, external hub enumeration, class discovery, automatic addressing and recursive hotplug cleanup.

[USB HID Driver](docs/usb-hid-driver.md) - shared USB keyboard and relative mouse class handling, mouse report descriptor parsing, wheel, hotplug and system input integration.

[USB Mass Storage Driver](docs/usb-mass-storage-driver.md) - shared USB BOT/SCSI block driver, automatic FAT/exFAT mounting and E-Z drive letters, hotplug and read-only media.
