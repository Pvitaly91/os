# Synchronization Manager — syscall ABI 5 / module ABI v19

## Призначення

Синхронізація незалежних Ring 3 задач без busy-wait. Shared Memory Manager надає спільний буфер, IPC передає handle та протокольні повідомлення, Synchronization Manager визначає, коли задача може отримати ресурс або продовжити виконання. Під час звичайних читань і записів спільної пам'яті ядро не викликається.

- [core/sync.hpp](../src/core/sync.hpp) — переносима таблиця з FIFO-чергами, правами, правилами захоплення й передачі ресурсу.
- [sync_runtime.cpp](../platform/x86/sync_runtime.cpp) — x86 інтеграція з PIT, фізичним алокатором, планувальником і завершенням задач.
- [task_runtime.cpp](../platform/x86/task_runtime.cpp) — WaitingSync та збереження результату очікування в контексті задачі; задача в цьому стані не потрапляє до Ready, до вручення ресурсу, timeout, закриття або shutdown.

16 одночасних об'єктів, максимум 8 записів ACL і 8 чергових задач на об'єкт (загалом 8 живих задач у поточному Task Manager). Вся таблиця в одній сторінці 4 КіБ, виділеній на запит і звільненій після останнього об'єкта. Немає окремої фонової служби. У поточній однопроцесорній моделі критичні секції відключають IRQ на короткий час; коли задача блокується, її контекст зберігає власні EFLAGS, наступна задача отримує свої. Планувальник перевіряє тайм-аути лише у WaitingSync, а не опитує об'єкти з користувацького режиму.

## API

INT 80h, capability Sync=256. Номери усіх попередніх викликів незмінні. Контракт [user_calls.hpp](../src/core/user_calls.hpp), обгортки [user_api.hpp](../src/apps/user_api.hpp).

| Hex | Виклик | Аргумент / результат |
| --- | --- | --- |
| 700 | SyncCreate | SyncCreateRequest: kind, initial, maximum; handle або статус |
| 701 | SyncGrant | SyncGrantRequest: handle, task, rights; статус |
| 702 | SyncWait | SyncWaitRequest: handle, timeout; статус |
| 703 | SyncSignal | SyncSignalRequest: handle, count; статус |
| 704 | SyncReset | handle; статус |
| 705 | SyncClose | handle; статус |
| 706 | SyncInfo | SyncInfoRequest: handle, out; SyncRecord і статус |

Handle ненульовий, менший за 0x80000000, ніколи не повторюється в межах завантаження. SyncInfo повертає kind, creator, value, maximum, holder, waiters, rights, abandoned. Права SyncWaitRight=1, SyncSignalRight=2, SyncAll=3; 0 відкликає права. Власник об'єкта має обидва права, єдиний може надавати їх живим задачам із Sync і закривати об'єкт. Користувач із wait-правом на Mutex може його звільнити тільки як чинний holder. Відкликання/зміна прав активного waiter або holder відхиляється Busy. Видача handle без grant не надає доступу. Підтримувані програми — SYSCALL.APP та IPC.APP, решта Ring 3 поки не мають Sync.

## Примітиви

- Mutex (kind=1): maximum=1, initial=0 вільний або 1 захоплений творцем. Нерекурсивний: повторне захоплення повертає Busy. Signal(1) лише чинним holder; передача Mutex першій задачі черги атомарна, до її повторного dispatch. Якщо сторонній holder виходить або аварійно завершується, перший waiter (або наступний, хто захопить) отримує Abandoned і **вже володіє** Mutex. Потрібно перевірити й відновити захищені дані, потім Signal(1).
- Semaphore (kind=2): initial від 0 до maximum, maximum 1..0x7FFFFFFF. Wait забирає один дозвіл. Signal(n) додає n дозволів (переповнення відхиляється без зміни стану), одразу передає дозволи FIFO waiters. Дозволи не мають власників і не повертаються автоматично при виході задачі.
- AutoEvent (kind=3): initial 0/1, maximum=1. Signal(1) пробуджує одну задачу або зберігає один сигнал; повторне встановлення не накопичує сигнали. Wait споживає сигнал.
- ManualEvent (kind=4): initial 0/1, maximum=1. Signal(1) пробуджує всіх waiters і залишає подію встановленою, наступні Wait також успішні до Reset. Reset обох типів очищує сигнал, не скасовує вже вручене завершення.

Timeout=0 — неблокувальна спроба, якщо недоступно повертає Timeout. 1..0x7FFFFFFF — відносні такти PIT (100 Гц, десять мілісекунд); SyncForever=0xFFFFFFFF — нескінченне очікування. Результати Ok, Timeout, Abandoned, NoPeer, Interrupted, Denied, Busy, BadArgument, BadAddress, Unavailable. Перед Signal протерміновані waiters видаляються, порівняння враховує wrap 32-бітного лічильника. Передача ресурсу або результату зберігається в контексті задачі навіть якщо об'єкт після цього закрито.

Закриття або завершення **творця об'єкта** видаляє об'єкт і пробуджує всіх незавершених waiters із NoPeer; це окремий випадок від втрати стороннього holder (Abandoned). Права інших об'єктів і запис waiter автоматично очищаються при виході задачі. Shutdown перериває ще заблоковані очікування з Interrupted; програма повинна обробляти статус і завершитися. Творець повинен координувати закриття з користувачами: уже передані ресурси не відкликаються заднім числом, handle після закриття не діє.

## Приклад

```cpp
auto mutex = syncCreate(Mutex);
// Передати handle через IPC після syncGrant(mutex, peer, SyncWaitRight).
auto rc = syncWait(mutex, 100);
if (rc == Ok || rc == Abandoned) {
    // Якщо Abandoned: перевірити й відновити спільні дані.
    // Робота зі спільним буфером.
    syncSignal(mutex);
}
```

## Перевірки

SYSCALL.APP: S — локальні перевірки, права, реальний міжпроцесний mutex, спільний лічильник (1000+1000), semaphore, event, timeout, пробудження при Close, контрольований #PF стороннього holder та Abandoned. W — сервер з нескінченним очікуванням, F10 — перевірка Interrupted. Лічильник dispatches заблокованої задачі не змінюється за 5 тактів. Немає блокувального очікування під користувацьким spinlock.

[tests/sync.cpp](../tests/sync.cpp) перевіряє FIFO, кілька waiters, обидва типи Event, overflow Semaphore, права, wrap таймера, ліміти, закриття й втрату holder. [tests/qemu.ps1](../tests/qemu.ps1) перевіряє реальний Ring 3 контекст і нульове залишкове споживання: `SYNC EXIT objects=0 waiters=0 held=0`.

Обмеження: UP x86, фіксовані ліміти, без recursive mutex, пріоритетного успадкування, wait-any/wait-all, детекції циклів deadlock або SMP spinlocks. Window Manager та перенесення Files/Editor до Ring 3 є наступними окремими етапами.

### Результат ABI v19 (26.12.2026)

| Перевірка | Release | IDE Trace |
| --- | --- | --- |
| CTest Win32 / x64 | 19/19 + 19/19 PASS | повторно використано перевірені host tools |
| QEMU (включно з негативними сценаріями) | 23/23 PASS | 23/23 PASS |
| Synchronization, VM 3 МіБ | PASS | PASS |
| Пік керованої RAM у сценарії sync (увесь сценарій) | 328 КіБ | 336 КіБ |
| Registry / виділена сторінка | 3072 / 4096 байтів | 3072 / 4096 байтів |
| Залишок об'єктів / waiters / held | 0/0/0 | 0/0/0 |
| kernel.bin | 77 824 байти | 81 920 байтів |

Обидва профілі підтвердили S у тексті та графіці, спільний лічильник 2000, жодних dispatch за 5 тактів у WaitingSync, NoPeer при закритті, Abandoned після контрольованого #PF (vector 14, error 5), Interrupted при F10 та повернення всіх блоків. Початковий прогін виявив відсутній IpcOpen у діагностиці W; виправлено, остаточні повні прогони rc=0.

Через брак місця D: Release створено в `C:\Users\admin\AppData\Local\Temp\os-sync-v19\system-c1bfb6867325`, IDE Trace — `system-8f2575f7d358` у тому ж корені. Запуск:

```powershell
cd "D:\DEV\CPP\OS"
.\run.cmd -NoBuild -BuildRoot "C:\Users\admin\AppData\Local\Temp\os-sync-v19"
```

Журнали: `work/sync-build-final.log`, `work/sync-qemu-final.log`, `work/sync-trace-build.log`, `work/sync-trace-qemu.log`. Окремі тестові каталоги: `C:\Users\admin\AppData\Local\Temp\accept-6448af165c89` (Release), `accept-d38c5ba5ba06` (IDE Trace). Попередні образи не видалялися. Фізичне обладнання не перевірялося.
