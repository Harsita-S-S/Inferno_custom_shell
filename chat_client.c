/*
 * chat_client.c — Chat Client (Full Featured)
 *
 * Compile:  gcc chat_client.c -o chat_client -lpthread
 * Run:      ./chat_client <host> <port>
 *
 * Commands:
 *   /list              — see who is online
 *   /history [n]       — show last N messages (default 10)
 *   /reply <id> <msg>  — reply to a specific message
 *   /block <username>  — block a user
 *   @username <msg>    — private message
 *   @all <msg>         — message everyone explicitly
 *   /quit              — leave
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <stdint.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netdb.h>

#define BUF_SIZE   512
#define NAME_SIZE   32
#define MODULO     256

static int     sockfd;
static uint8_t enc_key;
static char    my_name[NAME_SIZE];
static pthread_t recv_tid;

/* ── Send: 2-byte length prefix + encrypted ─────────────── */
static void send_msg(int fd, const char *text) {
    int len = strlen(text);
    if (len <= 0) return;
    uint8_t *enc = malloc(len);
    memcpy(enc, text, len);
    for (int i = 0; i < len; i++)
        enc[i] = (enc[i] + enc_key) % MODULO;
    uint16_t nlen = htons((uint16_t)len);
    write(fd, &nlen, 2);
    write(fd, enc, len);
    free(enc);
}

/* ── Receive: 2-byte length prefix + decrypt ────────────── */
static int recv_msg(int fd, char *out, int maxlen) {
    uint16_t nlen;
    if (read(fd, &nlen, 2) <= 0) return -1;
    int len = ntohs(nlen);
    if (len <= 0 || len >= maxlen) return -1;
    int got = 0;
    while (got < len) {
        int n = read(fd, out + got, len - got);
        if (n <= 0) return -1;
        got += n;
    }
    for (int i = 0; i < len; i++)
        out[i] = (out[i] + MODULO - enc_key) % MODULO;
    out[len] = '\0';
    return len;
}

/* ── Receive thread ──────────────────────────────────────── */
static void *recv_thread(void *arg) {
    (void)arg;
    recv_tid = pthread_self();
    char msg[BUF_SIZE];
    while (1) {
        memset(msg, 0, BUF_SIZE);
        if (recv_msg(sockfd, msg, BUF_SIZE - 1) <= 0) {
            printf("\n[Disconnected from server]\n");
            break;
        }
        printf("\r\033[36m%s\033[0m\n> ", msg);
        fflush(stdout);
    }
    pthread_exit(NULL);
}

/* ── Send thread ─────────────────────────────────────────── */
static void *send_thread(void *arg) {
    (void)arg;
    char input[BUF_SIZE];

    while (1) {
        printf("> "); fflush(stdout);
        memset(input, 0, BUF_SIZE);
        if (!fgets(input, BUF_SIZE, stdin)) break;
        char *nl = strchr(input, '\n'); if (nl) *nl = '\0';
        if (!strlen(input)) continue;

        /* /quit */
        if (strcmp(input, "/quit") == 0 || strcmp(input, "exit") == 0) {
            send_msg(sockfd, "/quit");
            pthread_cancel(recv_tid);
            break;
        }

        /* /list */
        if (strcmp(input, "/list") == 0) {
            send_msg(sockfd, "/list"); continue;
        }

        /* /history [n] */
        if (strncmp(input, "/history", 8) == 0) {
            send_msg(sockfd, input); continue;
        }

        /* /reply <id> <text> */
        if (strncmp(input, "/reply ", 7) == 0) {
            send_msg(sockfd, input); continue;
        }

        /* /block <username> */
        if (strncmp(input, "/block ", 7) == 0) {
            send_msg(sockfd, input); continue;
        }

        /* @all or @user */
        if (input[0] == '@') {
            send_msg(sockfd, input); continue;
        }

        /* Normal message — just send text, server adds name + timestamp */
        send_msg(sockfd, input);
    }
    pthread_exit(NULL);
}

/* ── main ────────────────────────────────────────────────── */
int main(int argc, char *argv[]) {
    if (argc < 3) {
        printf("Usage: %s <host> <port>\n", argv[0]);
        exit(1);
    }

    struct hostent *host = gethostbyname(argv[1]);
    if (!host) { fprintf(stderr, "Unknown host: %s\n", argv[1]); exit(1); }

    sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) { perror("socket"); exit(1); }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(atoi(argv[2]));
    memcpy(&addr.sin_addr.s_addr, host->h_addr, host->h_length);

    if (connect(sockfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect"); exit(1);
    }

    printf("\n╔══════════════════════════════════════╗\n");
    printf("║      Connected to Chat Server        ║\n");
    printf("║  /list             — online users    ║\n");
    printf("║  /history [n]      — past messages   ║\n");
    printf("║  /reply <id> <msg> — reply message   ║\n");
    printf("║  /block <user>     — block user      ║\n");
    printf("║  @user <msg>       — private message ║\n");
    printf("║  @all <msg>        — message all     ║\n");
    printf("║  /quit             — leave           ║\n");
    printf("╚══════════════════════════════════════╝\n\n");

    /* Receive encryption key */
    read(sockfd, &enc_key, 1);

    /* Enter username */
    printf("Enter username: ");
    fgets(my_name, NAME_SIZE, stdin);
    char *nl = strchr(my_name, '\n'); if (nl) *nl = '\0';
    write(sockfd, my_name, strlen(my_name));

    printf("\nWelcome, %s! Emojis supported 😊\n\n", my_name);

    pthread_t tid_send, tid_recv;
    pthread_create(&tid_recv, NULL, recv_thread, NULL);
    pthread_create(&tid_send, NULL, send_thread, NULL);

    pthread_join(tid_send, NULL);
    pthread_join(tid_recv, NULL);

    close(sockfd);
    printf("Goodbye!\n");
    return 0;
}
