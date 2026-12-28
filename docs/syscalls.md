# System Call Manager — IA-32

> Integration r1: [Frozen syscall ABI 17](integration-stabilization.md). The canonical numbered registry is src/core/syscalls.def; module ABI remains 33.

> **v31:** [Unified Window Surface API](unified-window-surface.md) — module ABI 31, syscall ABI 16, User GDI ABI 2. See the updated surface contract; this document retains the previous milestone's details.


> **v30:** [Window Manager Ring 3](window-manager-ring3.md). Module ABI 30, syscall ABI 15. WINMGR.APP runs placement, routing and interactive geometry policy in its own Ring 3 address space; kernel retains authoritative resources and fallback.

> **Оновлення v29:** [Display Server](display-server.md). Module ABI 29, syscall ABI 14. Композиція видимих областей керованих вікон перенесена в DISPLAY.APP (Ring 3). Window Manager, перевірка плану та копіювання пікселів драйвером залишаються в Ring 0; збережено резервний шлях. Нижче наведено історичні відомості.


> **Оновлення v28:** [User Mode GUI](user-gui.md). Module ABI 28, syscall ABI 13. GUI.LIB завантажується в Ring 3 за адресою 0xDBC30000. Кнопки, діалоги й редагування полів виконуються клієнтом; Window Manager та композиція залишаються в ядрі. Нижче збережено історичні відомості попередніх етапів.


> **Оновлення v27:** [User Mode GDI](user-gdi.md). Module ABI 27, syscall ABI 12. GDI.LIB — динамічна бібліотека Ring 3 за адресою 0xDBC20000, GUI і графічний бекенд залишаються привілейованими. Нижче можуть залишатися описи попереднього етапу.


> **Оновлення v26:** [Taskbar Service у Ring 3](user-taskbar.md) переносить TASKBAR.APP до окремого службового процесу. Поточний module ABI 26, syscall ABI 11. Нижче збережено історичні відомості попередніх етапів.


> **Оновлення v25:** [System UI у Ring 3](user-system-ui.md) переносить DESKTOP.APP, SHELL.APP та SETTINGS.APP до користувацького режиму. Поточний module ABI 25, syscall ABI 10. Нижче збережено історичні відомості попередніх етапів.

> **Оновлення v24:** [User Mode Library Manager](user-libraries.md) завантажує CONIO/TUI з диска у Ring 3; спільний код read-only, приватні дані, syscall ABI 9, module ABI 24. Для Files та Editor статичне компонування v23 більше не використовується. Нижче збережено опис попередніх етапів.

> **Оновлення v23:** FILES.APP та EDITOR.APP виконуються в Ring 3; syscall ABI 8, module ABI 23. Див. [Files та Editor у Ring 3](user-documents.md). Описи попередніх етапів і результати їхніх тестів нижче збережено як історичні.

Системні модулі: ABI v22. Користувацький syscall ABI: **7**. Реалізація — [syscalls.cpp](../platform/x86/syscalls.cpp), контракт — [user_calls.hpp](../src/core/user_calls.hpp), користувацькі обгортки — [user_api.hpp](../src/apps/user_api.hpp).

## Шлюз і політика доступу

Програма передає номер виклику в EAX, один скалярний аргумент або 32-бітну віртуальну адресу запиту — в EBX, виконує INT 0x80. CPU переходить з CPL 3 у CPL 0 через IDT та TSS. Диспетчер перевіряє поточну задачу, номер виклику, право доступу та всі сторінки буферів (Present, U/S, R/W для запису, переповнення адрес). Структури запитів і рядки копіюються в локальну пам’ять ядра; адреси вихідних даних перевіряються перед записом. Повернення — EAX; інші цілочисельні регістри та EFLAGS зберігаються.

| Біт | Capability | Призначення |
| --- | --- | --- |
| 1 | Basic | Пам’ять, час, сон, завершення, журнал |
| 2 | ReadFiles | Читання файлів і каталогів |
| 4 | WriteFiles | Запис, створення, копіювання, видалення |
| 8 | UI | Консоль, графіка, ввід |
| 16 | Devices | Тон, стан мережі, статистика IRQ |
| 32 | Tasks | Знімок задач, запуск зареєстрованих фонових програм |
| 64 | Ipc | Іменовані/анонімні скриньки та повідомлення |
| 128 | Shared | Спільні фізичні буфери з правами на відображення |
| 256 | Sync | Mutex, Semaphore, Event, блокування задач |
| 512 | Applications | Independent application lifecycle |

WORKER.APP, CPU.APP і PROBE.APP мають тільки Basic. IPC.APP має Basic|Ipc|Shared|Sync. SYSCALL.APP має усі дев’ять прав, лише коли є поточною foreground-задачею. Програма не може сама змінювати capability. Дані драйверів, Session, фізичні адреси CR3 і вказівники на функції ядра не передаються новим API. Інші foreground-програми все ще працюють через довірений Ring 0 ABI.

## Номери та аргументи

| Номери (hex) | Виклики |
| --- | --- |
| 00–08 | Exit, Current, Allocate, Release, Stats, Sleep, Log, Ticks, StopRequested (попередній ABI) |
| 09–0A | Version, Capabilities |
| 100–104 | FileMask, FileSpace, FileStat, FileList, FileRead |
| 110–114 | FileCreate, FileSave, FileCopy, FileMkdir, FileRemove |
| 200–205 | ConsoleField, VideoMode, VideoFill, VideoText, Present, InputEvent |
| 300–302 | Tone, Link, IrqStats |
| 400–401 | TaskList, TaskStart |
| 500–504 | IpcOpen, IpcFind, IpcSend, IpcReceive, IpcClose |
| 600–605 | SharedCreate, SharedGrant, SharedMap, SharedUnmap, SharedClose, SharedInfo |
| 700–706 | SyncCreate, SyncGrant, SyncWait, SyncSignal, SyncReset, SyncClose, SyncInfo |
| 800-804 | AppLaunch, AppInfo, AppArguments, AppWait, AppDetach |

Виклики 00–08 зберігають попередній контракт (див. [User Mode](user-mode.md)). Version повертає 6. Capabilities повертає маску прав. Exit завершує задачу; для foreground аргумент 1 завершує сеанс, інші значення повертають до відповідної оболонки. Для файлових викликів результат 0 означає успіх, малі ненульові значення — `os::Error`. Для нових викликів помилки шлюзу: `0xFFFFFFFF` (невідомий номер), `0xFFFFFFFE` (неприпустима адреса), `0xFFFFFFFD` (немає права), `0xFFFFFFFC` (сервіс недоступний), `0xFFFFFFFB` (аргумент), `0xFFFFFFFA` (не вдалося створити задачу). FileMask, Version, Capabilities, InputEvent та Link повертають відповідне скалярне значення при успіху.

- `FileList` повертає до 16 записів із наступним індексом або `Invalid` в кінці каталогу; виконується копіювання записів без callback із Ring 3.
- `FileRead` приймає 64-бітне зміщення; розмір буфера одного читання або запису — до 64 КіБ. Шляхи абсолютні, UTF-8, до 1536 байтів включно з NUL. Запис у системний каталог C:\OS і видалення кореня заборонені; записи з атрибутами системний/прихований/лише читання захищені від видалення.
- `ConsoleField` перевіряє межі 80×25; `VideoFill` перевіряє прямокутник, `VideoText` — початкову позицію, колір і рядок. Малювання/введення належать поточному foreground-сеансу, не є віконним API. Mode перевіряється перед піксельними операціями. `InputEvent` очікує клавішу/подію миші; структура Pointer необов'язкова.
- `Tone` приймає 0 для вимкнення або 20–20000 Гц; `Link` повертає 0/1 чи Unavailable. Прямий I/O та MMIO залишаються недоступними.
- `TaskList` копіює обмежений знімок записів без CR3 та інших внутрішніх адрес. `TaskStart` дозволяє тільки відомі фонові APP, без довільного образу чи передачі прав.

- `IpcOpen`, `IpcFind`, `IpcSend`, `IpcReceive`, `IpcClose` описано в [IPC Manager](ipc.md), разом із новими статусами помилок.

- `SharedCreate`, `SharedGrant`, `SharedMap`, `SharedUnmap`, `SharedClose`, `SharedInfo` описано в [Shared Memory Manager](shared-memory.md).

- SyncCreate, SyncGrant, SyncWait, SyncSignal, SyncReset, SyncClose, SyncInfo — [Synchronization Manager](synchronization.md).

## Перевірка

SYSCALL.APP запускається з каталогу TOOLS (F4, End, Up, Enter) або F4 з графічної оболонки. При старті виконує діагностику читання, capability, неправильних адрес, перетину сторінок, захисту C:\OS, меж UI і списку задач. F2 створює D:\SYSCALL і два нові файли, перевіряє створення, копіювання, збереження, відмову перезапису та видалення; якщо каталог уже є, тест не змінює його. F3 запускає WORKER.APP. Esc повертає до оболонки. COM1 містить `SYSCALL CHECK PASS`, `SYSCALL WRITE PASS`, `SYSCALL TASK START PASS`.

QEMU acceptance перевіряє текстовий та графічний запуск, двічі файлові операції, запуск Worker, відсутність залишкових задач, адресних просторів і фізичних блоків. PROBE.APP також перевіряє Denied для файлового, UI та task API.

### Результат перевірки ABI v16

26.12.2026: release `build/system-2bebfee1f2c3` і IDE Trace `build/system-c66093e851eb`. Обидва профілі: CTest x64 16/16, Win32 16/16; приймальний тест QEMU — 20 запусків на профіль (у тому числі очікувані негативні сценарії), обидва завершено з кодом 0. Сценарій `syscalls` (8 МіБ RAM) створив 10 адресних просторів; після завершення `TASKS EXIT live=0`, `VMM EXIT live=0`, `MEM EXIT blocks=0`. Пік керованої пам’яті — 308 КіБ (release), 316 КіБ (trace). Розмір kernel.bin — 69 632 байти (68 КіБ). Гостьове ядро при цьому лишається 32-бітним.

Журнали у робочому каталозі: `work/syscall-build.log`, `work/syscall-qemu.log`, `work/syscall-trace-build.log`, `work/syscall-qemu-trace.log`. Тестові пари та знімки QEMU створено окремо під `C:\Users\admin\AppData\Local\Temp\accept-84cb8d9cdc96` (release) та `accept-07f6224118eb` (trace), оскільки вільного місця на D: не вистачало для приймальних тестів.

## Межі реалізації

Немає довільних виконуваних файлів, постійних файлових дескрипторів, користувацьких облікових записів/ACL, драйверного API у Ring 3 або SMP. Виклики проходять через наявні синхронні сервіси ядра; тривалі файлові й графічні операції можуть відкладати витіснення в ядрі. Окремий приватний supervisor-стек SYSCALL.APP збільшено до 48 КіБ для файлових викликів, його користувацький стек — 80 КіБ. Фонові задачі не отримали додаткової пам’яті стека. Ядро має зарезервований діапазон до 96 КіБ, а RTL8139 переміщено в іншу резидентну область; це зміна схеми завантаження, а не вимога до CPU.

[User Mode Window API](user-windows.md) у версії 7 додає виклики 0x900–0x904 і право Windows. WINDOW.APP отримує Basic, Windows і Shared. Наступний крок — перенесення FILES.APP та EDITOR.APP до Ring 3.

ABI 6: [Application Manager](applications.md). FILEINFO.APP: Basic|ReadFiles. AppInfo/AppArguments: Basic; AppLaunch/AppWait/AppDetach: Applications. Independent Exit takes the application exit code in EBX.

**ABI 23 (persistent settings):** SystemState includes startup preference and save status; SystemUpdate accepts validated text/graphical startup selection. See [Persistent Settings](settings-persistence.md). Rebuild the kernel and user-mode modules together.

## Stage 6 additive extensions

See [Stage 6](stabilization-stage6.md) for FileWatch (0x0108, ReadFiles),
ApplicationMetadata (0x0c0e, Basic), and TaskMetadata (0x0404, Tasks). All
historical syscall identifiers and wire offsets are retained. FileWatch
provides a coalescing per-drive revision, not a lossless event queue.
