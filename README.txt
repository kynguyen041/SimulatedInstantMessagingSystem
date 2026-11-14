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
