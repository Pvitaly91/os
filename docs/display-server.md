# Display Server — v29

> v32: [Zero-Copy Surface Compositor](zero-copy-compositor.md) preserves the DISPLAY.APP planning protocol while changing the trusted raster source.


> **v30:** [Window Manager Ring 3](window-manager-ring3.md). Module ABI 30, syscall ABI 15. WINMGR.APP runs placement, routing and interactive geometry policy in its own Ring 3 address space; kernel retains authoritative resources and fallback.

DISPLAY.APP (ID 22, module ABI 29) — окремий системний процес Ring 3, не бібліотека та не звичайний застосунок. Завантаження через модульний loader, приватний CR3 та стек, у Task Manager стан Waiting Display. Звичайна програма не може запускати цей компонент через AppLaunch/TaskStart або отримувати його capability.

## Розподіл функцій

- FILES.APP, EDITOR.APP, WINDOW.APP: як раніше малюють власний вміст через User GDI/GUI або Shared Memory Window API.
- DISPLAY.APP: бере незмінний знімок видимих поверхонь і пошкодженої області, розбиває її на неперекривні прямокутники, вибирає найвищу видиму поверхню та координати джерела для кожного прямокутника. Обчислення перекриття та планування композиції виконуються в Ring 3, включно з перетягуванням, зміною розміру, мінімізацією, фокусом і закриттям.
- Ядро: віконні handle/PID, z-order, фокус та маршрутизація вводу, управління пам'яттю поверхонь, рамки й панель керованих вікон, перевірка плану, низькорівневий blit. Немає прямої передачі framebuffer, VRAM, вказівників ядра, shared mapping усіх клієнтів або I/O-портів серверу.
- Драйвер VGA: копіює тільки перевірені прямокутники та обслуговує апаратні режими/курсор.

Це перший етап Display Server, не заміна Window Manager або драйвера. Shell, проєктована консоль та пряме малювання одновіконного режиму продовжують використовувати попередні шляхи.

## Протокол

[display_protocol.hpp](../src/core/display_protocol.hpp), [user_calls.hpp](../src/core/user_calls.hpp), [display.cpp](../src/apps/display.cpp).

Syscall ABI 14: DisplayReceive (0xE00), DisplayReply (0xE01), capability DisplayService. Вузький RPC без довільних IPC endpoint, файлових операцій, доступу до дисплея або виділення пам'яті. Shared Memory тут не потрібна: передається геометрія, не пікселі.

DisplayRequest — 176 байтів: token, ширина/висота робочої області, dirty, до чотирьох видимих/намальованих шарів (знизу вгору, ідентифікатор площини, frame, source). DisplayResponse — 2276 байтів: token, count, до 81 команди. Границя 81 випливає з максимум 9 інтервалів на кожній осі для чотирьох прямокутників. Прямокутники можуть бути більшими за одну клітинку цього поділу.

Перед будь-яким blit ядро перевіряє номер запиту, межі, джерело кожної команди, відповідність frame/source, відсутність перекриття команд, відсутність вищого видимого шару та повне покриття dirty. Порядок команд довільний, оскільки вони не перетинаються. Відповідь з неповним покриттям, неправильним джерелом, недійсною площиною або застарілим token відхиляється цілком.

## Життєвий цикл

Відкладений старт під час першого реального repaint кешованого вікна. Прямий режим на малому обсязі RAM, VGA text та проєктований 320x200 не запускають сервера. Один процес живе до завершення графічної сесії, а не створюється для кожного кадру. Між запитами спить у WaitingDisplay; процесор може перейти у HLT. При виході у текстовий режим він отримує Interrupted і завершується; image, stack, page directory повертаються до пулу.

Під час короткого синхронного RPC scheduler не перемикається на інший графічний клієнт, тому snapshot та raster target залишаються узгодженими. Є 100 PIT ticks (близько секунди) deadline серверного обчислення та обробка завершення процесу. При відмові завантаження, fault, timeout, недоступності відповіді чи помилці драйвера працює резервний композитор ядра. На відміну від користувацького процесу, fallback може виконуватися без додаткової RAM. Автоматичного restart у межах тієї ж графічної сесії немає; наступний вхід у графічний режим є новою спробою.

Новий framebuffer не створюється. Існуючі кеші VRAM/RAM застосовуються без копіювання до процесу сервера. Плата за ізоляцію — додатковий процес, page tables, синхронний context switch та перевірка прямокутників. Точний вплив на FPS на фізичному процесорі ще не виміряно.
## Verification (build 3987f716c221)

- Host CTest: 21/21 x64 and 21/21 Win32. 512 randomized scenes independently checked pixel-by-pixel, with negative protocol checks.
- QEMU: 29/29 cold-boot scenarios, including direct 2 MiB, three independent cached windows at 3 MiB, shared user-window surfaces, graphical mode changes, drag/resize, and missing DISPLAY.APP fallback.
- Five clean Ring 3 server lifetimes, 195 plans, 239 blits, 10 deliberately malformed replies rejected; no live tasks/address spaces/shared objects or allocations after shutdown.
- Nine reference screenshot hashes are equal to v28, including the three-window scene, two shared user windows, resize, drag and restored text/graphics modes.

| Managed memory peak | v28 | v29 |
|---|---:|---:|
| Direct 2 MiB | 328 KiB | 328 KiB |
| Reserve 3 MiB | 528 KiB | 528 KiB |
| Three windows 3 MiB | 748 KiB | 796 KiB |
| Cached 8 MiB | 2376 KiB | 2424 KiB |

The 48 KiB measured service overhead includes the 16 KiB image, 24 KiB combined privileged/user stacks and address-space/allocator overhead. Kernel image size 108 -> 112 KiB. No new framebuffer. The fallback for an absent server and invalid protocol responses were exercised; separate injected server fault/timeout, real hardware and FPS were not measured.

Evidence: [result](evidence/display-v29/result.txt), [QEMU](evidence/display-v29/acceptance.log), [mode-change/resize](evidence/display-v29/pages-acceptance.log), [missing server](evidence/display-v29/no-display-acceptance.log).