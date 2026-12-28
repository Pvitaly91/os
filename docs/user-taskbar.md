# Taskbar Service — Ring 3, v26

> **Оновлення v29:** [Display Server](display-server.md). Module ABI 29, syscall ABI 14. Композиція видимих областей керованих вікон перенесена в DISPLAY.APP (Ring 3). Window Manager, перевірка плану та копіювання пікселів драйвером залишаються в Ring 0; збережено резервний шлях. Нижче наведено історичні відомості.


> **Оновлення v27:** [User Mode GDI](user-gdi.md). Module ABI 27, syscall ABI 12. GDI.LIB — динамічна бібліотека Ring 3 за адресою 0xDBC20000, GUI і графічний бекенд залишаються привілейованими. Нижче можуть залишатися описи попереднього етапу.


TASKBAR.APP (модуль ID 9) більше не є резидентним кодом Ring 0 за фізичною адресою 0x70000. Це OSM1 Program з relocations, власним PID, CR3 та entry `void app_main(unsigned)`. Спеціальна роль службового фонового процесу не є загальним Application Manager launch: `independentProgram(Taskbar)` і `foregroundProgram(Taskbar)` повертають false. Kernel loader запускає максимум один екземпляр, коли потрібна графічна сесія. У текстовому режимі процес не виділяється.

## Межа ядра

Module ABI 26, syscall ABI 11. Нове право PanelService (8192) доступне лише TASKBAR.APP. Крім ідентифікації, журналу та Exit, служба має лише два спеціалізовані виклики:

| Виклик | Номер | Результат |
| --- | --- | --- |
| PanelReceive | 0xD00 | Копія PanelRequest, блокування до запиту або Interrupted при завершенні. |
| PanelReply | 0xD01 | Перевірка PanelResponse та передача відповіді; блокування до наступного запиту або завершення. |

Це окремий обмежений IPC/RPC-канал системної служби, а не загальнодоступний іменований endpoint існуючого IPC Manager. Shell зберігає SystemPanel (0xC03); ядро перетворює його або виклик проєктованого текстового інтерфейсу на IPC-запит. Власний код Taskbar у Ring 3 обчислює hit-test та layout, формує не більше 32 команд з inline-текстом до 31 байта. PanelRequest 36 байтів і PanelResponse 1804 байти не містять вказівників. Token зв'язує запит і відповідь.

Перед малюванням ядро перевіряє token, кількість і тип команд, колір, завершення рядка, межі екрана та дозволеної панелі/рамки. Hit-test не може містити команди малювання. Лише після перевірки всієї відповіді драйвер отримує команди; Taskbar не має доступу до framebuffer, драйверів, вводу, файлів, бібліотек, heap, IPC-портів чи довільних системних викликів.

## Планування та ресурси

State WaitingPanel блокує службу між запитами. Синхронний запит тимчасово блокує клієнта, пріоритетно запускає службу та відновлює клієнта після відповіді. Виклики з supervisor-стека сесії теж використовують планувальник, не входячи в код програми на стеку ядра. Timeout у 100 PIT ticks (номінально 1 с) завершує службу, якщо вона не виконає запит; аварійне завершення звільняє клієнта. Звичайний перехід до іншої програми та зміна роздільності зберігають той самий Taskbar; перехід у текстовий режим або завершення звільняють його. При F10 служба залишається доступною до завершення синхронізації дисків.

Стек служби 24 КіБ (16 КіБ supervisor, 8 КіБ user). Образ програми 16 КіБ. Окремі таблиці сторінок та стек звільняються при завершенні. Немає polling, окремого framebuffer, CONIO/TUI, таймера перемальовування або резидентного образу Taskbar у Ring 0. У графічному режимі службовий процес займає один з восьми слотів задач.

## Сумісність

Збережено колишній вигляд панелі, кнопки Files/Editor/Settings, Back/close у проєктованій консолі, усі підтримувані відеорежими. TASKBAR.APP видно в каталозі як Component, але він не запускається вручну. GDI/GUI, Window Manager, драйвери, резидентний CONIO/TUI та керування відеорежимом поки знаходяться в ядровому контурі; ця зміна не створює незалежний user-mode compositor.

## Перевірки

Host: перевірка статусу службового модуля, заборони дубліката, WaitingPanel, некоректних token/меж/типів/рядків/кількості команд. Guest: перевірки ABI, capability, недоступності чужих API та неправильного token перед першим коректним RPC. Acceptance перевіряє CPL3 кожного Taskbar, успішні draw та hit-test, повне завершення служби й відсутність витоків задач та CR3. Повідомлення `PANEL EXIT pid=... draw=... hit=...` фіксує кількість завершених RPC для конкретного процесу.

Фізичне обладнання й ARM не перевірено. Навмисне зависання або fault служби окремим QEMU-сценарієм поки не ін'єктовано.


## v26 acceptance (2026-12-26)

- Host x64/Win32: 21/21 + 21/21.
- QEMU: 28/28 scenarios; exit code 0.
- Taskbar: 14 starts and 14 exits, 46 draw and 4 hit-test replies; 241 VMM map/free pairs; 272 library map/unmap pairs.
- Lifecycle: no task in text mode; HLT while waiting; the same PID across display modes and applications; release on text entry; new PID on the next graphics entry.
- 2 MiB VM: managed memory 896 KiB, peak 288 KiB (v25: 240 KiB), all allocations released. The service consumes one of eight task slots in graphics mode.
- KERNEL.BIN: 98304 bytes, at the existing 96 KiB boot layout limit. TASKBAR.APP: 16384 bytes. A dedicated service fault/timeout injection and physical hardware were not tested.

Evidence: [taskbar-v26](evidence/taskbar-v26/), including taskbar log, QMP, screenshots, acceptance logs, final exit code and RAM test. Build: system-7b6fcc36ed7f (OS-MODULES-v26).
