#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define USERS 3
#define MAX_TEXT 128
#define FRAME_SIZE (4 + MAX_TEXT)
#define SIGNAL_COUNT 6

typedef struct {
    int from_user[2]; /* [0] read by server; [1] write by user */
    int to_user[2];   /* [0] read by user; [1] write by server */
} Channels;

typedef struct {
    unsigned char data[FRAME_SIZE];
    size_t have;
} FrameReader;

typedef struct {
    unsigned char sender;
    unsigned char receiver;
    uint16_t length;
    char text[MAX_TEXT + 1];
} Message;

typedef struct {
    int sender;
    int receiver;
    const char *text;
} PreparedMessage;

static const PreparedMessage messages[] = {
    {1, 1, "All men are mortal."},
    {1, 2, "Socrates is a man."},
    {1, 3, "Therefore, Socrates is mortal."},
    {2, 1, "We know what we are,"},
    {2, 3, "But know not what we may be."},
    {3, 1, "We wish you a prosperous Year of the Dragon!"}
};

/* Only async-signal-safe operations occur in this handler. */
static volatile sig_atomic_t notifications[SIGNAL_COUNT];

static void notification_handler(int signo)
{
    int index = signo - SIGRTMIN;
    if (index >= 0 && index < SIGNAL_COUNT && notifications[index] < 1000000)
        ++notifications[index];
}

static void fail(const char *where)
{
    perror(where);
    _exit(EXIT_FAILURE);
}

static void close_checked(int fd)
{
    if (fd >= 0 && close(fd) == -1)
        fail("close");
}

static void install_handlers(sigset_t *blocked, sigset_t *waiting)
{
    struct sigaction action;
    int i;
    if (SIGRTMIN + SIGNAL_COUNT - 1 > SIGRTMAX) {
        fprintf(stderr, "Not enough real-time signals\n");
        exit(EXIT_FAILURE);
    }
    if (sigemptyset(blocked) == -1) fail("sigemptyset");
    for (i = 0; i < SIGNAL_COUNT; ++i)
        if (sigaddset(blocked, SIGRTMIN + i) == -1) fail("sigaddset");
    if (sigprocmask(SIG_BLOCK, blocked, waiting) == -1) fail("sigprocmask block");
    memset(&action, 0, sizeof(action));
    action.sa_handler = notification_handler;
    action.sa_flags = SA_RESTART;
    if (sigemptyset(&action.sa_mask) == -1) fail("sigemptyset handler");
    for (i = 0; i < SIGNAL_COUNT; ++i)
        if (sigaction(SIGRTMIN + i, &action, NULL) == -1) fail("sigaction");
    /* sigsuspend(waiting) atomically restores the old mask while sleeping. */
}

static void notify(pid_t process, int sig_index)
{
    if (kill(process, SIGRTMIN + sig_index) == -1) fail("kill");
}

static void write_exact(int fd, const void *buffer, size_t amount)
{
    const unsigned char *p = buffer;
    while (amount > 0) {
        ssize_t written = write(fd, p, amount);
        if (written == -1 && errno == EINTR) continue;
        if (written <= 0) fail("write");
        p += written;
        amount -= (size_t)written;
    }
}

static void set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    if (flags == -1) fail("fcntl get");
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) fail("fcntl set");
}

/* Fixed-size 132-byte frames: sender, receiver, big-endian length, text/padding. */
static void encode_message(unsigned char frame[FRAME_SIZE], int from, int to,
                           const char *text)
{
    size_t n = strlen(text);
    if (from < 1 || from > USERS || to < 1 || to > USERS || n > MAX_TEXT) {
        fprintf(stderr, "Invalid outgoing message\n");
        _exit(EXIT_FAILURE);
    }
    memset(frame, 0, FRAME_SIZE);
    frame[0] = (unsigned char)from;
    frame[1] = (unsigned char)to;
    frame[2] = (unsigned char)(n >> 8);
    frame[3] = (unsigned char)n;
    memcpy(frame + 4, text, n);
}

static Message decode_message(const unsigned char frame[FRAME_SIZE])
{
    Message m;
    unsigned int n = ((unsigned int)frame[2] << 8) | frame[3];
    if (frame[0] < 1 || frame[0] > USERS || frame[1] < 1 ||
        frame[1] > USERS || n > MAX_TEXT) {
        fprintf(stderr, "Malformed received frame\n");
        _exit(EXIT_FAILURE);
    }
    m.sender = frame[0];
    m.receiver = frame[1];
    m.length = (uint16_t)n;
    memcpy(m.text, frame + 4, n);
    m.text[n] = '\0';
    return m;
}

static void print_message(int receiver, const Message *m)
{
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "user_%d_received_msg_from_user_%d: %s\n",
                          receiver, m->sender, m->text);
    if (length < 0 || (size_t)length >= sizeof(line)) {
        fprintf(stderr, "Output formatting failed\n");
        _exit(EXIT_FAILURE);
    }
    write_exact(STDOUT_FILENO, line, (size_t)length);
}

static void print_sent(int from, int to, const char *content)
{
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "user_%d_sent_msg_to_user_%d: %s\n",
                          from, to, content);
    if (length < 0 || (size_t)length >= sizeof(line)) {
        fprintf(stderr, "Output formatting failed\n");
        _exit(EXIT_FAILURE);
    }
    write_exact(STDOUT_FILENO, line, (size_t)length);
}

typedef void (*FrameCallback)(const unsigned char *, void *);

/* Reads complete frames while available; never assumes read() aligns to write().
 * Returns 1 on EOF, 0 if the next read would block. */
static int drain_frames(int fd, FrameReader *reader, FrameCallback callback, void *ctx)
{
    for (;;) {
        ssize_t n = read(fd, reader->data + reader->have, FRAME_SIZE - reader->have);
        if (n > 0) {
            reader->have += (size_t)n;
            if (reader->have == FRAME_SIZE) {
                callback(reader->data, ctx);
                reader->have = 0;
            }
        } else if (n == 0) {
            if (reader->have != 0) {
                fprintf(stderr, "Incomplete frame before EOF\n");
                _exit(EXIT_FAILURE);
            }
            return 1;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        } else {
            fail("read");
        }
    }
}

static void wait_for_notification(const sigset_t *waiting)
{
    /* Signals are blocked outside sigsuspend; thus a signal arriving between
       the previous read and this call stays pending and cannot be lost. */
    if (sigsuspend(waiting) != -1 || errno != EINTR) fail("sigsuspend");
}

static void user_receive_frame(const unsigned char frame[FRAME_SIZE], void *ctx)
{
    int me = *(int *)ctx;
    Message m = decode_message(frame);
    if (m.receiver != me) {
        fprintf(stderr, "Message delivered to wrong user\n");
        _exit(EXIT_FAILURE);
    }
    print_message(me, &m);
}

static void run_user(int me, Channels channels[USERS], pid_t server_pid,
                     const sigset_t *waiting)
{
    FrameReader reader = {{0}, 0};
    int i, index = me - 1;
    int read_fd = channels[index].to_user[0];
    int write_fd = channels[index].from_user[1];
    for (i = 0; i < USERS; ++i) {
        close_checked(channels[i].from_user[0]);
        close_checked(channels[i].to_user[1]);
        if (i != index) {
            close_checked(channels[i].from_user[1]);
            close_checked(channels[i].to_user[0]);
        }
    }
    set_nonblocking(read_fd);
    for (i = 0; i < (int)(sizeof(messages) / sizeof(messages[0])); ++i) {
        unsigned char frame[FRAME_SIZE];
        if (messages[i].sender != me) continue;
        encode_message(frame, me, messages[i].receiver, messages[i].text);
        write_exact(write_fd, frame, sizeof(frame));
        print_sent(me, messages[i].receiver, messages[i].text);
        notify(server_pid, index);
    }
    close_checked(write_fd);
    notify(server_pid, index); /* wake server to observe EOF, even with no data */
    for (;;) {
        if (drain_frames(read_fd, &reader, user_receive_frame, &me)) break;
        wait_for_notification(waiting);
    }
    close_checked(read_fd);
    _exit(EXIT_SUCCESS);
}

typedef struct {
    int user_index;
    Channels *channels;
    pid_t *child_pids;
} ServerContext;

static void server_relay_frame(const unsigned char frame[FRAME_SIZE], void *ctx_ptr)
{
    ServerContext *ctx = ctx_ptr;
    Message m = decode_message(frame);
    int target = m.receiver - 1;
    if (m.sender != ctx->user_index + 1) {
        fprintf(stderr, "Sender ID does not match pipe\n");
        _exit(EXIT_FAILURE);
    }
    write_exact(ctx->channels[target].to_user[1], frame, FRAME_SIZE);
    notify(ctx->child_pids[target], USERS + target);
}

static void run_server(Channels channels[USERS], pid_t children[USERS],
                       const sigset_t *waiting)
{
    FrameReader readers[USERS] = {0};
    int eof[USERS] = {0};
    int completed = 0, i;
    for (i = 0; i < USERS; ++i) {
        close_checked(channels[i].from_user[1]);
        close_checked(channels[i].to_user[0]);
        set_nonblocking(channels[i].from_user[0]);
    }
    while (completed < USERS) {
        for (i = 0; i < USERS; ++i) {
            ServerContext context = {i, channels, children};
            if (!eof[i] && drain_frames(channels[i].from_user[0],
                                         &readers[i], server_relay_frame, &context)) {
                eof[i] = 1;
                ++completed;
                close_checked(channels[i].from_user[0]);
            }
        }
        if (completed < USERS) wait_for_notification(waiting);
    }
    for (i = 0; i < USERS; ++i) {
        close_checked(channels[i].to_user[1]);
        notify(children[i], USERS + i); /* wake user to observe EOF */
    }
    for (i = 0; i < USERS; ++i) {
        int status;
        pid_t result;
        do {
            result = waitpid(children[i], &status, 0);
        } while (result == -1 && errno == EINTR);
        if (result == -1) fail("waitpid");
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            fprintf(stderr, "User %d exited abnormally\n", i + 1);
            exit(EXIT_FAILURE);
        }
    }
}

int main(void)
{
    Channels channels[USERS];
    pid_t children[USERS];
    sigset_t blocked, waiting;
    int i;

    /* All handlers are installed, and their signals blocked, BEFORE fork. */
    install_handlers(&blocked, &waiting);
    for (i = 0; i < USERS; ++i) {
        if (pipe(channels[i].from_user) == -1) fail("pipe from user");
        if (pipe(channels[i].to_user) == -1) fail("pipe to user");
    }
    for (i = 0; i < USERS; ++i) {
        children[i] = fork();
        if (children[i] == -1) fail("fork");
        if (children[i] == 0) run_user(i + 1, channels, getppid(), &waiting);
    }
    run_server(channels, children, &waiting);
    if (sigprocmask(SIG_SETMASK, &waiting, NULL) == -1) fail("sigprocmask restore");
    return EXIT_SUCCESS;
}
