/*
 * chat_server.c — Multi-Threaded Chat Server (Full Featured)
 *
 * Compile:  gcc chat_server.c -o chat_server -lpthread
 * Run:      ./chat_server <port>
 *
 * Features:
 *   - Multiple clients via pthreads
 *   - Username login
 *   - Broadcast with timestamps
 *   - Private messaging: @username <message>
 *   - Reply to message: /reply <msg_id> <text>
 *   - @all — broadcast explicitly to everyone
 *   - /list — online users
 *   - /history [n] — last N messages (default 10)
 *   - /block <username> — block a user
 *   - Auto-show last 10 messages on join
 *   - XOR encryption (MODULO 256, emoji safe)
 *   - Length-prefixed messages (null-byte safe)
 *   - Chat history saved to chat_history.log
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>

#define MAX_CLIENTS    20
#define BUF_SIZE      512
#define NAME_SIZE      32
#define MODULO        256
#define LOG_FILE      "chat_history.log"
#define MAX_HISTORY   200
#define HISTORY_SHOW   10

typedef struct {
    int    fd;
    int    uid;
    char   name[NAME_SIZE];
    char   blocked[MAX_CLIENTS][NAME_SIZE];
    int    block_count;
} Client;

typedef struct {
    int  id;
    char sender[NAME_SIZE];
    char text[BUF_SIZE];
    char timestamp[16];
} HistoryEntry;

static Client        *clients[MAX_CLIENTS];
static int            client_count = 0;
static int            uid_next     = 1;
static pthread_mutex_t mutex       = PTHREAD_MUTEX_INITIALIZER;
static uint8_t        enc_key;
static FILE          *log_fp;
static HistoryEntry   history[MAX_HISTORY];
static int            history_count = 0;
static int            msg_id_next   = 1;

static void get_timestamp(char *buf, int size) {
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    snprintf(buf, size, "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec);
}

static int save_history(const char *sender, const char *text) {
    int idx = history_count % MAX_HISTORY;
    history[idx].id = msg_id_next++;
    strncpy(history[idx].sender, sender, NAME_SIZE - 1);
    strncpy(history[idx].text,   text,   BUF_SIZE  - 1);
    get_timestamp(history[idx].timestamp, sizeof(history[idx].timestamp));
    if (history_count < MAX_HISTORY) history_count++;
    return history[idx].id;
}

static void encrypt_buf(uint8_t *buf, int len) {
    for (int i = 0; i < len; i++)
        buf[i] = (buf[i] + enc_key) % MODULO;
}

static void decrypt_buf(uint8_t *buf, int len) {
    for (int i = 0; i < len; i++)
        buf[i] = (buf[i] + MODULO - enc_key) % MODULO;
}

static void send_msg(int fd, const char *text) {
    int len = strlen(text);
    if (len <= 0) return;
    uint8_t *enc = malloc(len);
    memcpy(enc, text, len);
    encrypt_buf(enc, len);
    uint16_t nlen = htons((uint16_t)len);
    write(fd, &nlen, 2);
    write(fd, enc, len);
    free(enc);
}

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
    decrypt_buf((uint8_t *)out, len);
    out[len] = '\0';
    return len;
}

static void log_msg(const char *who, const char *text) {
    if (!log_fp) return;
    char ts[16]; get_timestamp(ts, sizeof(ts));
    fprintf(log_fp, "[%s] %s: %s\n", ts, who, text);
    fflush(log_fp);
}

static int is_blocked(Client *receiver, const char *sender_name) {
    for (int i = 0; i < receiver->block_count; i++)
        if (strcmp(receiver->blocked[i], sender_name) == 0) return 1;
    return 0;
}

static void broadcast(const char *text, int skip_uid, const char *sender_name) {
    pthread_mutex_lock(&mutex);
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] && clients[i]->uid != skip_uid)
            if (!is_blocked(clients[i], sender_name))
                send_msg(clients[i]->fd, text);
    pthread_mutex_unlock(&mutex);
}

static void send_to_uid(int uid, const char *text) {
    pthread_mutex_lock(&mutex);
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] && clients[i]->uid == uid) {
            send_msg(clients[i]->fd, text); break;
        }
    pthread_mutex_unlock(&mutex);
}

static void private_msg(const char *from, const char *target,
                         const char *text, int sender_uid) {
    char buf[BUF_SIZE];
    char ts[16]; get_timestamp(ts, sizeof(ts));
    int  found = 0;

    snprintf(buf, sizeof(buf), "[%s] 🔒 PM from %s: %s", ts, from, text);

    pthread_mutex_lock(&mutex);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i] && strcmp(clients[i]->name, target) == 0) {
            if (!is_blocked(clients[i], from)) {
                send_msg(clients[i]->fd, buf);
                found = 1;
            } else { found = -1; }
            break;
        }
    }
    pthread_mutex_unlock(&mutex);

    if      (found ==  1) snprintf(buf, sizeof(buf), "[PM sent to %s] ✅", target);
    else if (found == -1) snprintf(buf, sizeof(buf), "[!] %s has blocked you", target);
    else                  snprintf(buf, sizeof(buf), "[!] User '%s' not found", target);
    send_to_uid(sender_uid, buf);
}

static void send_history(int uid, int n) {
    pthread_mutex_lock(&mutex);
    int total = history_count;
    int start = total > n ? total - n : 0;
    char buf[BUF_SIZE];

    int fd = -1;
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] && clients[i]->uid == uid) { fd = clients[i]->fd; break; }

    if (fd == -1) { pthread_mutex_unlock(&mutex); return; }

    send_msg(fd, "── Chat History ───────────────────");
    for (int i = start; i < total; i++) {
        int idx = i % MAX_HISTORY;
        snprintf(buf, sizeof(buf), "[#%d][%s] %s: %s",
                 history[idx].id, history[idx].timestamp,
                 history[idx].sender, history[idx].text);
        send_msg(fd, buf);
    }
    send_msg(fd, "───────────────────────────────────");
    pthread_mutex_unlock(&mutex);
}

static void send_list(int uid) {
    char list[BUF_SIZE] = "👥 Online: ";
    pthread_mutex_lock(&mutex);
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i]) {
            strncat(list, clients[i]->name, BUF_SIZE - strlen(list) - 2);
            strncat(list, " ",              BUF_SIZE - strlen(list) - 1);
        }
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] && clients[i]->uid == uid) {
            send_msg(clients[i]->fd, list); break;
        }
    pthread_mutex_unlock(&mutex);
}

static void block_user(Client *c, const char *target) {
    char buf[BUF_SIZE];
    if (c->block_count >= MAX_CLIENTS) {
        send_to_uid(c->uid, "[!] Block list full"); return;
    }
    strncpy(c->blocked[c->block_count++], target, NAME_SIZE - 1);
    snprintf(buf, sizeof(buf), "🚫 Blocked %s", target);
    send_to_uid(c->uid, buf);
}

static void handle_reply(Client *c, const char *args) {
    int reply_id;
    char reply_text[BUF_SIZE], buf[BUF_SIZE], ts[16];
    get_timestamp(ts, sizeof(ts));

    if (sscanf(args, "%d %511[^\n]", &reply_id, reply_text) != 2) {
        send_to_uid(c->uid, "Usage: /reply <msg_id> <text>"); return;
    }

    pthread_mutex_lock(&mutex);
    char orig_text[BUF_SIZE]    = "(not found)";
    char orig_sender[NAME_SIZE] = "?";
    for (int i = 0; i < history_count; i++) {
        int idx = i % MAX_HISTORY;
        if (history[idx].id == reply_id) {
            strncpy(orig_text,   history[idx].text,   BUF_SIZE  - 1);
            strncpy(orig_sender, history[idx].sender, NAME_SIZE - 1);
            break;
        }
    }
    pthread_mutex_unlock(&mutex);

    snprintf(buf, sizeof(buf),
             "[%s] ↩ %s → %s: \"%s\"\n   %s",
             ts, c->name, orig_sender, orig_text, reply_text);

    pthread_mutex_lock(&mutex);
    int id = save_history(c->name, buf);
    pthread_mutex_unlock(&mutex);

    char tagged[BUF_SIZE];
    snprintf(tagged, sizeof(tagged), "[#%d] %s", id, buf);
    log_msg(c->name, tagged);
    broadcast(tagged, -1, c->name);
}

static void add_client(Client *c) {
    pthread_mutex_lock(&mutex);
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (!clients[i]) { clients[i] = c; client_count++; break; }
    pthread_mutex_unlock(&mutex);
}

static void remove_client(int uid) {
    pthread_mutex_lock(&mutex);
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] && clients[i]->uid == uid) {
            clients[i] = NULL; client_count--; break;
        }
    pthread_mutex_unlock(&mutex);
}

void *handle_client(void *arg) {
    Client *c = (Client *)arg;
    char    buf[BUF_SIZE], ts[16];

    write(c->fd, &enc_key, 1);

    int n = read(c->fd, c->name, NAME_SIZE - 1);
    if (n <= 0) goto done;
    c->name[n] = '\0';
    char *nl = strchr(c->name, '\n'); if (nl) *nl = '\0';

    /* Show history on join */
    send_history(c->uid, HISTORY_SHOW);

    /* Announce join */
    get_timestamp(ts, sizeof(ts));
    snprintf(buf, sizeof(buf), "[%s] 🟢 %s joined the chat.", ts, c->name);
    printf("%s\n", buf);
    log_msg("SERVER", buf);
    broadcast(buf, -1, "SERVER");

    while (1) {
        memset(buf, 0, BUF_SIZE);
        if (recv_msg(c->fd, buf, BUF_SIZE - 1) <= 0) break;

        if (strncmp(buf, "/quit", 5) == 0 || strncmp(buf, "exit", 4) == 0) break;

        if (strncmp(buf, "/list", 5) == 0)    { send_list(c->uid); continue; }

        if (strncmp(buf, "/history", 8) == 0) {
            int n2 = HISTORY_SHOW;
            sscanf(buf + 8, "%d", &n2);
            send_history(c->uid, n2); continue;
        }

        if (strncmp(buf, "/reply ", 7) == 0)  { handle_reply(c, buf + 7); continue; }
        if (strncmp(buf, "/block ", 7) == 0)  { block_user(c, buf + 7);   continue; }

        if (strncmp(buf, "@all ", 5) == 0) {
            char full[BUF_SIZE], tagged[BUF_SIZE];
            get_timestamp(ts, sizeof(ts));
            snprintf(full, sizeof(full), "[%s] 📢 %s (to all): %s", ts, c->name, buf + 5);
            pthread_mutex_lock(&mutex);
            int id = save_history(c->name, full);
            pthread_mutex_unlock(&mutex);
            snprintf(tagged, sizeof(tagged), "[#%d] %s", id, full);
            log_msg(c->name, tagged);
            broadcast(tagged, -1, c->name);
            continue;
        }

        if (buf[0] == '@') {
            char target[NAME_SIZE], text[BUF_SIZE];
            if (sscanf(buf + 1, "%31s %511[^\n]", target, text) == 2) {
                log_msg(c->name, buf);
                private_msg(c->name, target, text, c->uid);
            }
            continue;
        }

        /* Regular broadcast */
        char full[BUF_SIZE], tagged[BUF_SIZE];
        get_timestamp(ts, sizeof(ts));
        snprintf(full, sizeof(full), "[%s] %s: %s", ts, c->name, buf);
        pthread_mutex_lock(&mutex);
        int id = save_history(c->name, full);
        pthread_mutex_unlock(&mutex);
        snprintf(tagged, sizeof(tagged), "[#%d] %s", id, full);
        log_msg(c->name, tagged);
        broadcast(tagged, c->uid, c->name);
        send_to_uid(c->uid, tagged);
    }

    get_timestamp(ts, sizeof(ts));
    snprintf(buf, sizeof(buf), "[%s] 🔴 %s left the chat.", ts, c->name);
    printf("%s\n", buf);
    log_msg("SERVER", buf);
    broadcast(buf, -1, "SERVER");

done:
    close(c->fd);
    remove_client(c->uid);
    free(c);
    pthread_detach(pthread_self());
    return NULL;
}

int main(int argc, char *argv[]) {
    if (argc < 2) { printf("Usage: %s <port>\n", argv[0]); exit(1); }

    int port = atoi(argv[1]);
    log_fp   = fopen(LOG_FILE, "a");
    signal(SIGPIPE, SIG_IGN);

    srand((unsigned)time(NULL));
    enc_key = rand() % MODULO;

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    int opt  = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(port);

    if (bind(sfd,   (struct sockaddr *)&addr, sizeof(addr)) < 0) { perror("bind");   exit(1); }
    if (listen(sfd, 10) < 0)                                     { perror("listen"); exit(1); }

    printf("╔══════════════════════════════╗\n");
    printf("║    CHAT SERVER STARTED       ║\n");
    printf("║    Port : %-5d              ║\n", port);
    printf("║    Log  : %-18s  ║\n", LOG_FILE);
    printf("╚══════════════════════════════╝\n\n");

    while (1) {
        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);
        int new_fd = accept(sfd, (struct sockaddr *)&cli_addr, &cli_len);
        if (new_fd < 0) { perror("accept"); continue; }

        if (client_count >= MAX_CLIENTS) {
            write(new_fd, "Server full.\n", 13);
            close(new_fd); continue;
        }

        printf("[+] New connection: %s\n", inet_ntoa(cli_addr.sin_addr));

        Client *c = calloc(1, sizeof(Client));
        c->fd  = new_fd;
        c->uid = uid_next++;
        add_client(c);

        pthread_t tid;
        pthread_create(&tid, NULL, handle_client, c);
    }

    if (log_fp) fclose(log_fp);
    close(sfd);
    return 0;
}
