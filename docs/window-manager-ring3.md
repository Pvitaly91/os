# Window Manager — Ring 3 (v30)

Новий незалежний системний процес `C:\OS\APPS\WINMGR.APP` (module ID 23, module ABI 30, syscall ABI 15; у [v33 layout 2](system-layout.md) шлях `C:\OS\SYSTEM\WINMGR.APP`). Це не тестова програма WINDOW.APP і не DISPLAY.APP. Window Manager вирішує, що робити з вікном; Display Server вирішує, які фрагменти наявних поверхонь видимі. Драйвери виконують фактичне малювання.

## Розподіл відповідальності

- WINMGR.APP: початкове розташування і каскад вікон, вибір вікна при натисканні мишею або F12, відновлення через панель, згортання, захоплення заголовка/країв, переміщення, зміна розміру, максимізація/відновлення, визначення операції натискання кнопки закриття.
- Ring 0: стабільні слоти/поверхні, власник PID, фактичний z-order та фокус, перевірка рішень, маршрутизація повідомлень у черги, звільнення ресурсів, вибір безпечного фокуса після видалення/згортання, застосування обмежень. Звичайні клавіші та наведення без зміни стану обробляються локально для уникнення зайвих переходів між процесами. Відмальовування рамок і панелі кешованих вікон також поки в ядрі.
- DISPLAY.APP: план видимих прямокутників; ядро перевіряє план і передає blit драйверу. WINMGR.APP не тримає framebuffer, пікселі, вказівники чи клієнтські PID.

## IPC

`WmReceive (0xF00)` / `WmReply (0xF01)`, capability WmService, доступна тільки singleton WINMGR.APP. Запит 220 байтів (WmRequest), відповідь 96 байтів (WmResponse). Три типи: WmPlace, WmRoute, WmGeometry. Кожен запит містить token та незмінний знімок геометрії, до чотирьох слотів у z-order, поточну геометрію, межі екрана і подію вводу. Відповідь — рішення щодо фокуса, доставлення, згортання та/або геометрії. Ring 0 перевіряє token, тип, наявність слотів, межі робочої області, мінімальні розміри, стан захоплення та допустимість дії; рішення застосовує тільки після повної перевірки. Сторонні програми не можуть запускати цей компонент через AppLaunch/TaskStart і не мають IPC capability сервісу.

## Життєвий цикл та пам'ять

Завантаження на вимогу при створенні першого кешованого керованого вікна. Не завантажується в текстовому, проєктованому або прямому малопам'ятному графічному режимі. Приватний CR3 і 24 КіБ сумарного стека. Очікування в WaitingWm без busy loop. Під час короткого RPC планувальник виконує тільки сервер і очікувача, щоб не змінити знімок між запитом і commit. Дедлайн 100 PIT ticks; при недоступності, fault або timeout ядро повертається до спільної локальної політики. Повторний запуск — у наступній графічній сесії. Зупинка при виході в текстовий режим, усі ресурси звільняються. Немає додаткового framebuffer.

Код: [wm_protocol.hpp](../src/core/wm_protocol.hpp), [winmgr.cpp](../src/apps/winmgr.cpp), [gui_backend.cpp](../src/libs/gui_backend.cpp), [task_runtime.cpp](../platform/x86/task_runtime.cpp).

## Verification (build 125aa7a04f91)

- Host CTest x64 21/21 and Win32 21/21, including 512 drag-policy samples, out-of-bounds and stale-token negatives, routing, activation, capture, and prior pixel oracle.
- QEMU 30/30, including the new missing-WINMGR.APP fixture, which still uses DISPLAY.APP and independent Editor. Six clean service lifetimes, 83 accepted decisions (19 placement, 14 routing, 50 interactive geometry), 12 deliberately invalid replies rejected.
- Nine v29/v30 screenshot hashes identical, including three independent windows at 3 MiB, shared user windows, drag and resize.
- Clean shutdown, no leaked tasks, address spaces, mappings, IPC or allocations.

| Managed RAM peak | v29 | v30 |
|---|---:|---:|
| Direct 2 MiB | 328 KiB | 328 KiB |
| Reserve 3 MiB | 528 KiB | 528 KiB |
| Three windows 3 MiB | 796 KiB | 844 KiB |
| Cached 8 MiB | 2424 KiB | 2472 KiB |
| Shared user windows 8 MiB | 2568 KiB | 2616 KiB |

WINMGR.APP is 16 KiB, combined stacks 24 KiB, observed managed RAM overhead 48 KiB including address-space/allocator overhead. KERNEL.BIN 112 -> 116 KiB. No extra framebuffer. Fault/timeout handling is present but not separately fault-injected; physical hardware and FPS not measured.

Evidence: [result](evidence/wm-v30/result.txt), [acceptance](evidence/wm-v30/acceptance.log), [pages](evidence/wm-v30/pages-acceptance.log), [fallback](evidence/wm-v30/no-wm-acceptance.log).
