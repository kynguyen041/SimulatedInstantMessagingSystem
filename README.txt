COMPSCI 230 - Process and Signal: Simulated Instant Messaging System

BUILD / RUN
  make
  ./message_server
  make test                  # 200 repeated runs with exact-line verification
  python3 tests/stress_test.py 1000
  make submission            # generates submission.zip

OVERVIEW
  The parent is a relay server, and fork() creates exactly three users with
  IDs 1, 2, and 3. Each user sends its assigned hard-coded messages, closes
  its sender pipe, and stays alive to receive messages. The parent relays
  every message and closes the outgoing pipes when all senders reach EOF;
  users drain remaining frames, see EOF, and exit. The parent waitpid()s all
  three users. No dynamic heap allocation is necessary.

PIPE TOPOLOGY
  For each user i, from_user[i] points from user i to server and to_user[i]
  points from server to user i. Six pipes total. An index [0] is the read end;
  [1] is the write end.

  Process        Keeps                                Closes after fork
  Server         from_user[i][0], to_user[i][1]        from_user[i][1], to_user[i][0]
  User i         from_user[i][1], to_user[i][0]        opposite ends of i's pipes;
                                                       all four ends of each other
                                                       user's two pipes

  On shutdown user i closes from_user[i][1] after sending and to_user[i][0]
  at EOF. Server closes from_user[i][0] at EOF and to_user[i][1] when every
  user has finished sending. A stray inherited write end would prevent EOF.

WIRE PROTOCOL (R4)
  A message is one fixed-length, 132-byte frame:
    byte 0      sender ID (1..3)
    byte 1      receiver ID (1..3)
    bytes 2-3   unsigned payload byte length, big-endian (0..128)
    bytes 4-131 payload bytes followed by zero padding
  write_exact() retries interrupted/partial writes. drain_frames() keeps
  a per-pipe accumulator; it reads only the number of bytes still required
  for the current frame, emits a frame precisely when all 132 bytes arrive,
  and continues reading. It therefore works with fragmented or coalesced
  pipe writes/reads. Received fields and sender identity are validated.

SIGNALS (R5)
  SIGRTMIN+0,+1,+2 notify server of a write/closure by users 1,2,3.
  SIGRTMIN+3,+4,+5 notify users 1,2,3 of a write/closure by server.
  Real-time signals queue instead of coalescing like standard signals.
  install_handlers() blocks all six real-time signals and registers all
  sigaction handlers BEFORE any fork(), so children inherit safe handlers.
  Minimal handler increments volatile sig_atomic_t notification counters;
  it does no I/O. Signals remain blocked while the loops drain the pipes;
  sigsuspend() atomically unblocks and sleeps, avoiding lost-wakeup races.
  Each message write is immediately followed by kill() to its receiver.
  An additional kill() after closing a pipe wakes the reader for EOF.
  Readers use O_NONBLOCK so they cannot block on one empty pipe while another
  has work. All reads/writes check EINTR; waitpid() retries EINTR.

RUBRIC LOCATION GUIDE
  R1: Makefile; src/message_server.c; README.txt; ai_log.txt.
  R2: main() fork loop and run_server() waitpid loop.
  R3: main() pipe loop, run_user()/run_server() pipe-end close loops.
  R4: encode_message(), decode_message(), write_exact(), drain_frames().
  R5: notification_handler(), install_handlers(), notify(),
      wait_for_notification(), set_nonblocking().
  R6: run_user() after send loop; run_server() completed-EOF loop,
      close()/notify() shutdown, waitpid() loop.
  R7: messages[]; server_relay_frame(); print_sent(); print_message().

TESTING
  tests/stress_test.py compares the complete line multiset, checks for
  exit code 0, and applies a timeout on every run. For additional verification
  on a Linux host with valgrind installed:
    valgrind --trace-children=yes --leak-check=full ./message_server
  The per-run test checks process termination but does not independently
  inspect /proc for zombie processes. Observe process state separately.

NOTES
  ai_log.txt contains an honest template for required first-hand experiments,
  architectural design history, and manual verification. It must be completed
  by the student with genuine observations and publicly accessible chat links
  before submission; do not present template placeholders as finished work.
