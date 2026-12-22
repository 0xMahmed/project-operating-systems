# Operating Systems Project - Multi-Threaded Chat Systems (C++)

Two chat systems with a simple GUI (FLTK):

| | System A | System B |
|---|---|---|
| Technique | **Sockets + Multithreading** | **Shared Memory + Synchronization (Semaphores)** |
| Where do users run? | Different machines (over the network) | Same machine (different processes) |
| Programs | `socket_server` (console) + `socket_client` (GUI) | `shm_client` (GUI, start it once per user) |

Platform: **Linux** (Ubuntu / Debian / **WSL2** on Windows 11). It uses POSIX APIs
(`socket`, `shm_open`, `mmap`, `sem_*`, `pthread`).

## 1. Project structure

```
os-chat-project/
├── Makefile
├── common/
│   └── chat_window.hpp        GUI window used by BOTH systems (FLTK)
├── socket_chat/               ---- System A ----
│   ├── net_utils.hpp          send_all() + LineReader (TCP is a byte stream)
│   ├── server.cpp             TCP server, one thread per client, mutex
│   ├── chat_client.hpp/.cpp   client networking + receiver thread (no GUI)
│   └── client_gui.cpp         client program with GUI
├── shm_chat/                  ---- System B ----
│   ├── shm_chat.hpp/.cpp      shared memory + semaphores (no GUI)
│   └── shm_gui.cpp            chat program with GUI
├── tests/
│   ├── test_socket_protocol.py   12 automatic checks for System A
│   └── test_shm_stress.cpp       4 processes x 300 messages for System B
└── docs/                      (put your documentation + screenshots here)
```

## 2. Build

```bash
sudo apt update
sudo apt install g++ make libfltk1.3-dev
make                      # builds socket_server, socket_client, shm_client
```

On WSL2 you need Windows 11 (WSLg) to see the windows. On Windows 10 use a Linux VM.

## 3. Run System A (Sockets + Multithreading)

**Same machine** (3 terminals):

```bash
./socket_server 5000          # terminal 1
./socket_client               # terminal 2  -> dialogs ask: IP, port, username
./socket_client               # terminal 3
```

You can also skip the dialogs: `./socket_client 127.0.0.1 5000 alice`

**Different machines** (this is required by the assignment):

1. Put all machines on the same Wi-Fi / LAN (or a phone hotspot).
2. On the server machine find its IP: `hostname -I`  (example: `192.168.1.20`).
3. Allow the port: `sudo ufw allow 5000/tcp` (if ufw is enabled).
4. Start `./socket_server 5000` there.
5. On the other machines run `./socket_client`, enter `192.168.1.20`, port `5000`, and a name.

> **WSL2 warning:** by default WSL2 sits behind NAT, so other computers cannot reach
> the server inside it. For the demo run the **server on a real Linux machine / VM with a
> bridged adapter**, or enable *mirrored networking* (`networkingMode=mirrored` in
> `%UserProfile%\.wslconfig`, then `wsl --shutdown`). Clients can be in WSL2 without problems.

## 4. Run System B (Shared Memory + Semaphores)

Open one terminal per user, on the **same machine**:

```bash
./shm_client alice
./shm_client bob
./shm_client carol         # up to 8 users
```

## 5. Commands inside the chat (both systems)

| Command | Meaning |
|---|---|
| `hello` | public message to everybody |
| `/w bob hi` | private message to bob |
| `/users` | list online users |
| `/quit` | leave |

## 6. Automatic tests

```bash
# System A
./socket_server 5099 &
python3 tests/test_socket_protocol.py 5099

# System B
g++ -std=c++17 -pthread tests/test_shm_stress.cpp shm_chat/shm_chat.cpp -I shm_chat -o test_shm -lrt
./test_shm
```

## 7. Work distribution (5 students) - every student owns one part

| # | Part | Files | You must be able to explain |
|---|---|---|---|
| 1 | **Socket server** | `socket_chat/server.cpp`, `net_utils.hpp` | `socket/bind/listen/accept`; why one thread per client; why `g_clients` needs a mutex; what a race condition is; why messages are newline-delimited (TCP = byte stream); graceful shutdown |
| 2 | **Socket client + receiver thread** | `socket_chat/chat_client.hpp/.cpp` | `getaddrinfo/connect`; the login handshake; why a second thread is needed (`recv` blocks); how `shutdown()` wakes a blocked thread; `join()` |
| 3 | **GUI + thread-safe UI updates** | `common/chat_window.hpp`, `socket_chat/client_gui.cpp`, `Makefile` | event loop; why only the GUI thread may touch widgets; `Fl::lock` / `Fl::awake`; how callbacks connect GUI and network code |
| 4 | **Shared-memory core** | `shm_chat/shm_chat.hpp/.cpp` | `shm_open/ftruncate/mmap`; process-shared semaphores; the empty/full/mutex producer-consumer; the lock order and why there is no deadlock; crash recovery (`kill(pid,0)`) |
| 5 | **Shared-memory GUI + testing + docs + video** | `shm_chat/shm_gui.cpp`, `tests/`, `docs/` | how the app uses `ShmChat`; what the stress test proves; how to demonstrate both systems; compare sockets vs shared memory |

## 8. Demo video checklist (2-4 minutes)

1. Show `make` building without errors.
2. **System A:** server on machine 1, two clients on machines 2 and 3 (show the IPs). Public message, private message `/w`, `/users`, one client closes -> "left the chat".
3. **System B:** three `./shm_client` windows. Public + private message. Try a duplicate name -> error.
4. Run both automatic tests and show they pass.
5. Show `ls /dev/shm` while System B runs (the shared memory object `os_chat_shm`).

## 9. Troubleshooting

| Problem | Fix |
|---|---|
| `fltk-config: command not found` | `sudo apt install libfltk1.3-dev` |
| Client says "Cannot connect" | wrong IP/port, server not running, or firewall (`sudo ufw allow 5000/tcp`) |
| `bind: Address already in use` | another server uses the port; use another port: `./socket_server 5001` |
| System B says "Timed out waiting for the global lock" | a previous run crashed: `rm -f /dev/shm/sem.os_chat_lock /dev/shm/os_chat_shm` |
| Arabic text shows as boxes | FLTK has no Arabic shaping; use English in the chat |

## 10. Known limitations (be honest in the discussion)

* System A: a slow client can delay broadcasts (all sends happen under one mutex; we use a 3 s send timeout). No encryption/authentication.
* System A: the thread-per-client model does not scale to thousands of clients (a thread pool or `epoll` would).
* System B: max 8 users, 16 queued messages per user, 255 characters per message.
* System B: if a process is killed *while holding a semaphore*, the others can block; stale users are removed automatically on the next join, but the manual cleanup command in section 9 may be needed.
* System B works only on one machine (shared memory is local by definition).
