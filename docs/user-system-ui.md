# System UI в Ring 3 — v25, IA-32

> **Оновлення v27:** [User Mode GDI](user-gdi.md). Module ABI 27, syscall ABI 12. GDI.LIB — динамічна бібліотека Ring 3 за адресою 0xDBC20000, GUI і графічний бекенд залишаються привілейованими. Нижче можуть залишатися описи попереднього етапу.


> **Оновлення v26:** [Taskbar Service у Ring 3](user-taskbar.md) переносить TASKBAR.APP до окремого службового процесу. Поточний module ABI 26, syscall ABI 11. Нижче збережено історичні відомості попередніх етапів.

DESKTOP.APP (текстовий каталог програм), SHELL.APP (графічний робочий стіл) та SETTINGS.APP тепер мають entry `void app_main(unsigned)`, власний PID, CR3, образ, user stack, supervisor stack та capability-перевірені системні виклики. Всі зареєстровані модулі з роллю Program виконуються у Ring 3. Резидентний TASKBAR.APP має роль Panel, а не Program.

## API та межі прав

Module ABI 25, syscall ABI 10. `core/user_calls.hpp`, `platform/x86/syscalls.cpp`, `platform/x86/task_runtime.cpp`. Нове право SystemUI (4096) видається лише активному foreground-процесу з ID Home, Desktop або Settings.

| Виклик | Номер | Призначення |
| --- | --- | --- |
| SystemState | 0xC00 | Копійований SystemSnapshot: режим, доступні режими, ознаки пристроїв, налаштування, caller, повідомлення. |
| SystemUpdate | 0xC01 | Перевірене оновлення SystemPreferences із дозволеними для конкретного модуля полями. |
| SystemGlyph | 0xC02 | Перетворення текстового символу через CONIO для Desktop/Settings. |
| SystemPanel | 0xC03 | Малювання або hit-test taskbar для Shell, із перевіркою індексу та координат. |

DESKTOP.APP отримує Basic, UI, SystemUI, ReadFiles, Tasks; SHELL.APP — Basic, UI, SystemUI; SETTINGS.APP — Basic, UI, SystemUI, Devices, Tasks. Текстові клієнти не можуть використовувати повноекранні VideoFill/VideoText/Present, Shell не має ConsoleField. Всі три не мають WriteFiles або Documents. Settings отримує діагностичні значення CR3 через TaskList, але не має доступу до відповідних фізичних сторінок. TaskRecord тепер має 40 байтів замість 36; для інших клієнтів CR3 дорівнює нулю.

SystemSnapshot не містить вказівників ядра, драйверів, власників вікон або файлового браузера. Desktop може зберегти позицію вибору та ID дозволеної foreground-програми SYSCALL.APP; Shell — вибраний режим та ID SYSCALL.APP; Settings — акцент 0..2, швидкість миші 1..2 і доступний режим. Ядро перевіряє повернений Action, керує відкриттям/закриттям графічного режиму, запуском наступного модуля, синхронізацією дисків та завершенням задач.

## Робота інтерфейсу

Клієнтський адаптер у `src/apps/document_api.cpp` формує локальні таблиці Services із системних викликів. Desktop та Settings викликають LibraryOpen для CONIO/TUI; їхній текстовий код і приватні дані відокремлені від ядра. Shell не відкриває ці бібліотеки, його шпалери, значки та логіка вибору виконуються в user mode; малювання й taskbar делегуються через перевірені виклики. Всі клієнти зберігають існуючу навігацію, а Settings — доступ до Task Manager, RAM, IRQ, звуку й мережевого статусу.

Введення блокується у WaitingInput, а не опитується безперервним циклом. Витіснення user mode відбувається через існуючий Scheduler. При запуску наступного foreground-клієнта попередній зазвичай завершується; Files може очікувати Settings і відновитися після повернення. Це не нова постійно резидентна оболонка, окремий процес-композитор або новий IPC-протокол. Графічний Settings поки використовує існуючий проєктований текстовий UI. TASKBAR, GDI/GUI, драйвери та резидентний CONIO/TUI на стороні ядра не перенесені цим етапом. Механізм налаштувань залишається session-only.

## Перевірки

Кожен системний клієнт перевіряє ABI, право SystemUI, відхилення нульового адресного параметра, недозволеної зміни налаштувань, файлового запису, Document API та виклику невідповідного типу малювання. Лише після цього виводить `SYSTEM USER API READY`. QEMU acceptance перевіряє для кожного такого запуску `USER CALL id=... cpl=3`, відповідні відображення CONIO/TUI та відсутність витоків бібліотек, задач, CR3 і блоків пам'яті.

Не перевірено фізичне обладнання, ARM, а також модель довільних сторонніх системних UI-програм: SystemUI залишається закритою capability для трьох зареєстрованих ID.

### Результати збірки system-32233aa141cf

- CTest x64: 21/21; Win32: 21/21.
- QEMU: 27/27 сценаріїв (зокрема негативні завантаження, HDD, ISO, 2/3/8/64/128 МіБ RAM).
- 95 запусків системних програм: Desktop 48, Shell 32, Settings 15; кожен пройшов `SYSTEM USER API READY`. 63 запуски Files/Editor пройшли `DOCUMENT USER API READY`.
- 218 VMM MAP / 218 VMM FREE; 262 LIB MAP / 262 LIB UNMAP. Успішні сценарії завершилися без живих задач і виділених блоків.
- Розмір ядра 94 208 байтів (92 КіБ), як у v24. Сценарій ram-direct при 2 МіБ RAM: пік керованої пам'яті 240 КіБ, як у v24. Розміри модулів: Desktop 24 КіБ, Shell 28 КіБ, Settings 28 КіБ.
- Журнали й знімки екрана: `docs/evidence/system-ui-v25/`. Знімок `scheduler-workers.png` показує Settings і Files з Ring 3 та різними значеннями CR3.

Для запуску: `cd D:\DEV\CPP\OS`, потім `.\run.cmd -NoBuild`.
