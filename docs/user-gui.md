# User Mode GUI — v28

> **v31:** [Unified Window Surface API](unified-window-surface.md) — module ABI 31, syscall ABI 16, User GDI ABI 2. See the updated surface contract; this document retains the previous milestone's details.


> **v30:** [Window Manager Ring 3](window-manager-ring3.md). Module ABI 30, syscall ABI 15. WINMGR.APP runs placement, routing and interactive geometry policy in its own Ring 3 address space; kernel retains authoritative resources and fallback.

> **Оновлення v29:** [Display Server](display-server.md). Module ABI 29, syscall ABI 14. Композиція видимих областей керованих вікон перенесена в DISPLAY.APP (Ring 3). Window Manager, перевірка плану та копіювання пікселів драйвером залишаються в Ring 0; збережено резервний шлях. Нижче наведено історичні відомості.


GUI.LIB (ID 14, module ABI 28) — клієнтська динамічна бібліотека Ring 3 з relocations. Завантажувач забороняє її запуск у Ring 0. User Mode Library Manager має 4 стабільні слоти (CONIO, TUI, GDI, GUI); GUI.LIB відображається за адресою 0xDBC30000. Код і незмінні дані спільні та захищені від запису, змінний стан приватний для кожного процесу; після завершення останнього клієнта образ звільняється.

## Розподіл відповідальності

- GUI.LIB: розміщення, відображення та hit-test кнопок, макет діалогів, обробка клавіш/миші, фокус кнопок, редагування буфера, підтвердження/скасування/перегляд шляху. Виконує GDI клієнта.
- FILES.APP / EDITOR.APP: завантажують GUI.LIB та GDI.LIB лише для нативного графічного UI; бізнес-логіка, дані діалогів та результати залишаються в процесі. Текстовий режим як і раніше використовує CONIO/TUI.
- WINDOW.APP (Sketch): використовує GUI.LIB з власною XRGB8888-поверхнею та подіями Window API, без document broker. Кнопка очищення тепер з позначенням X.
- Ring 0: Window Manager, власність, фокус і маршрутизація подій, рамки, drag/resize, z-order, композиція, драйвери, syscall-валидація. Реалізація в gui_backend.cpp та gdi_backend.c вбудована в KERNEL.BIN. GUI.LIB не містить вказівників ядра і не має доступу до VGA/MMIO або I/O портів. Старий modal loop бекенду компілюється тільки в host-стенд.

## User GUI ABI 1.0

Див. [user_gui.hpp](../src/core/user_gui.hpp), [gui.cpp](../src/libs/gui.cpp), [user_libraries.hpp](../src/apps/user_libraries.hpp).

openGui(gdi, host, out) завантажує бібліотеку, виконує entry локально та повертає версіоновану таблицю. Callback-и host належать адресному простору застосунку; ядро їх не виконує. Для застосунку з власною поверхнею host=nullptr, button/hit/dialog/dialogStep використовують локальні пікселі та події. Режим document broker забезпечує open/input/begin/present/overlay і очікування подій через доступні syscall-и.

Syscall ABI 13: DocOverlay (0xA0A) замінює DocDialog. Ядро більше не отримує структуру діалогу або буфер редагування і не виконує цикл діалогу. DocOverlay починає інкрементальне оновлення поточного вікна власника, DocPresent компонує його, зберігаючи координати retained source. Для переміщеного кешованого вікна DocDraw транслює координати між frame/source після перевірки і обрізання до клієнтської області. Не дозволяється вказувати сторонній PID чи номер площини. Коли оновлення завершено, звичайний DocBegin відновлює повне малювання. Дані prompt/стан фокусу/редагування залишаються в Ring 3.

Сумісність: модуль ABI v27 та syscall ABI 12 більше не підходять до цієї збірки. API OsGui залишається адаптером для наявних програм; привілейовані операції керування чужими вікнами у таблиці клієнта — недоступні заглушки. Для нових незалежних програм є Window API та GDI/GUI локального поверхневого режиму. Бібліотека не є окремим процесом, вона виконується в контексті кожного застосунку. Це не повноцінний Display Server; глобальний compositor ще в Ring 0. Окремий довільний DLL-пошук та повна система універсальних віджетів не входять у цей етап.

## Пам'ять

Колишній conventional-слот GUI 0x48000–0x4FFFF не резервується для завантаження бібліотеки. Ліміт KERNEL.BIN 128 КіБ не змінено. GUI.LIB має розмір 16 КіБ, з них read-only 12 КіБ спільно та 4 КіБ приватно на PID. У звичайному текстовому режимі GUI/GDI не відображаються; виняток — явна діагностика SYSCALL.APP (L).
## Підсумок v28 — 26.12.2026

- Збірка system-ba003e97fafe (OS-MODULES-v28), Host x64 21/21, Win32 21/21, QEMU 28/28 (exit 0).
- Усі серійні журнали: 380 map/unmap бібліотек, GUI 32/32, 10 звільнень образу GUI, VMM 245/245. Відсутній резидентний LOAD GUI.LIB. Завершення з LIB EXIT images=0 mappings=0 та MEM EXIT blocks=0.
- У сценарії windows одночасно працюють три клієнти з однаковими фізичними адресами read-only GUI-коду та різними writable сторінками. У сценарії libraries дві реальні спроби запису в GUI entry дали #PF vector 14 error 7; обидва Probe завершилися, стан власника збережено. Host-тест окремо перевіряє button, clip/canary, hit-test, редагування, reject slash, перемикання фокусу, F2, Enter та кліки.
- Повний QEMU: графічний і текстовий Editor, створення папки, копіювання, скасування і підтвердження заміни, довгі шляхи, cached drag/resize/maximize і exact PNG round-trip, діалог після переміщення, 320/640/800/1024, HDD та ISO — PASS. Зображення shell-1024 та shell-320 збігаються з v27.
- Перший прогін мав невдале порівняння PNG через зміну рядка стану після закриття діалогу, а не через залишкові пікселі після resize. Діалог підтверджено на скріншоті зі зміщеним кешованим вікном. Перенесення перевірки діалогу після геометричних порівнянь дозволило повторити повний прогін без змін у гостьових бінарниках.

| Показник | v27 | v28 |
| --- | ---: | ---: |
| KERNEL.BIN | 96 КіБ | 108 КіБ |
| GUI.LIB | Ring 0 | 16 КіБ, Ring 3 |
| Managed peak, 2 MiB ram-direct | 308 КіБ | 328 КіБ |
| Managed peak, 3 MiB windows | 720 КіБ | 748 КіБ |

Фізичне обладнання та ARM не перевірено. Результати, serial logs, host tests і скріншоти: [gui-v28](evidence/gui-v28/).