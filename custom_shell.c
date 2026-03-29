#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <dirent.h>
#include <time.h>
#include <signal.h>
#include <readline/readline.h>
#include <readline/history.h>

#define SHELL_MAX_INPUT  1024
#define MAX_ARGS          100
#define HIST_FILE        ".shell_history.txt"

void sigchld_handler(int sig) {
    (void)sig;
    while (waitpid(-1, NULL, WNOHANG) > 0);
}

void print_prompt() {
    char cwd[512];
    getcwd(cwd, sizeof(cwd));
    char *user = getenv("USER");
    printf("\033[31mINFERNO\033[0m:\033[32m%s\033[0m > ", cwd);
    fflush(stdout);
}

void init_shell() {
    system("clear");
    printf("╔═══════════════════════════╗\n");
    printf("║      INFERNO TERMINAL     ║\n");
    printf("║  Type 'help' for commands ║\n");
    printf("╚═══════════════════════════╝\n\n");
}

void parse_args(char *input, char **args) {
    int i = 0;
    char *token = strtok(input, " \t");
    while (token != NULL && i < MAX_ARGS - 1) {
        args[i++] = token;
        token = strtok(NULL, " \t");
    }
    args[i] = NULL;
}

void handle_redirection(char **args) {
    for (int i = 0; args[i] != NULL; i++) {
        int fd = -1, target = -1;
        if (strcmp(args[i], ">") == 0 && args[i+1]) {
            fd = open(args[i+1], O_WRONLY|O_CREAT|O_TRUNC, 0644);
            target = STDOUT_FILENO;
        } else if (strcmp(args[i], ">>") == 0 && args[i+1]) {
            fd = open(args[i+1], O_WRONLY|O_CREAT|O_APPEND, 0644);
            target = STDOUT_FILENO;
        } else if (strcmp(args[i], "<") == 0 && args[i+1]) {
            fd = open(args[i+1], O_RDONLY);
            target = STDIN_FILENO;
        }
        if (fd != -1) {
            dup2(fd, target); close(fd);
            int j = i;
            while (args[j+2] != NULL) { args[j] = args[j+2]; j++; }
            args[j] = NULL; args[j+1] = NULL;
            i--;
        }
    }
}

void exec_command(char **args, int background) {
    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return; }
    if (pid == 0) {
        signal(SIGINT, SIG_DFL);
        handle_redirection(args);
        execvp(args[0], args);
        fprintf(stderr, "%s: command not found\n", args[0]);
        exit(1);
    } else {
        if (!background) waitpid(pid, NULL, 0);
        else printf("[%d] running in background\n", pid);
    }
}

void exec_pipe(char **args1, char **args2) {
    int pfd[2]; pipe(pfd);
    pid_t p1 = fork();
    if (p1 == 0) {
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[0]); close(pfd[1]);
        execvp(args1[0], args1);
        fprintf(stderr, "%s: command not found\n", args1[0]);
        exit(1);
    }
    pid_t p2 = fork();
    if (p2 == 0) {
        dup2(pfd[0], STDIN_FILENO);
        close(pfd[0]); close(pfd[1]);
        execvp(args2[0], args2);
        fprintf(stderr, "%s: command not found\n", args2[0]);
        exit(1);
    }
    close(pfd[0]); close(pfd[1]);
    waitpid(p1, NULL, 0);
    waitpid(p2, NULL, 0);
}

void frequent_command(int n) {
    FILE *f = fopen(HIST_FILE, "w");
    if (!f) return;
    for (int i = 0; i < history_length; i++) {
        HIST_ENTRY *e = history_get(history_base + i);
        if (e) fprintf(f, "%s\n", e->line);
    }
    fclose(f);
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
        "sort %s | uniq -c | sort -nr | awk '{$1=\"\"; print $0}' | head -n %d",
        HIST_FILE, n);
    system(cmd);
}

void show_help() {
    printf("\n\033[1m=== INFERNO SHELL — BUILT-IN COMMANDS ===\033[0m\n\n");
    printf("  %-32s %s\n", "help",                    "Show this help");
    printf("  %-32s %s\n", "exit",                    "Exit the shell");
    printf("  %-32s %s\n", "cd [path]",               "Change directory");
    printf("  %-32s %s\n", "pwd",                     "Print working directory");
    printf("  %-32s %s\n", "echo [text]",             "Print text");
    printf("  %-32s %s\n", "date",                    "Show current date/time");
    printf("  %-32s %s\n", "ls",                      "List files");
    printf("  %-32s %s\n", "history",                 "Show command history");
    printf("  %-32s %s\n", "frequent_command [n]",    "Top N used commands");
    printf("  %-32s %s\n", "mkdir [dir]",             "Create directory");
    printf("  %-32s %s\n", "rmdir [dir]",             "Remove directory");
    printf("  %-32s %s\n", "create_file [file]",      "Create empty file");
    printf("  %-32s %s\n", "cat [file]",              "Print file contents");
    printf("  %-32s %s\n", "numbered_cat [file]",     "Print file with line numbers");
    printf("  %-32s %s\n", "head [n] [file]",         "First N lines");
    printf("  %-32s %s\n", "tail [n] [file]",         "Last N lines");
    printf("  %-32s %s\n", "copy [src] [dst]",        "Copy file");
    printf("  %-32s %s\n", "move [src] [dst]",        "Move/rename file");
    printf("  %-32s %s\n", "rm [file]",               "Delete file");
    printf("  %-32s %s\n", "grep [pattern] [file]",   "Search in file");
    printf("  %-32s %s\n", "word_count [file]",       "Count words in file");
    printf("  %-32s %s\n", "append_to_file [file]",   "Append text to file");
    printf("  %-32s %s\n", "count_file [ext]",        "Count files by extension");
    printf("  %-32s %s\n", "count_nullfile",          "Count empty files");
    printf("  %-32s %s\n", "install [pkg]",           "sudo apt install");
    printf("  %-32s %s\n", "update",                  "sudo apt update && upgrade");
    printf("  %-32s %s\n", "man [cmd]",               "Show manual page");
    printf("\nSpecial syntax:\n");
    printf("  cmd &          Run in background\n");
    printf("  cmd1 | cmd2    Pipe output\n");
    printf("  cmd > file     Redirect output\n");
    printf("  cmd >> file    Append output\n");
    printf("  cmd < file     Redirect input\n\n");
}

int run_builtin(char **args) {
    if (!args[0]) return 0;

    if (strcmp(args[0], "exit") == 0) { printf("Goodbye!\n"); exit(0); }
    if (strcmp(args[0], "help") == 0) { show_help(); return 1; }
    if (strcmp(args[0], "cd")   == 0) { chdir(args[1] ? args[1] : getenv("HOME")); return 1; }

    if (strcmp(args[0], "pwd") == 0) {
        char cwd[512]; getcwd(cwd, sizeof(cwd)); printf("%s\n", cwd); return 1;
    }

    if (strcmp(args[0], "echo") == 0) {
        for (int i = 1; args[i]; i++) printf("%s%s", args[i], args[i+1] ? " " : "");
        printf("\n"); return 1;
    }

    if (strcmp(args[0], "date") == 0) {
        time_t t = time(NULL); printf("%s", ctime(&t)); return 1;
    }

    if (strcmp(args[0], "history") == 0) {
        for (int i = 0; i < history_length; i++) {
            HIST_ENTRY *e = history_get(history_base + i);
            if (e) printf("  %3d  %s\n", i+1, e->line);
        }
        return 1;
    }

    if (strcmp(args[0], "frequent_command") == 0) {
        frequent_command(args[1] ? atoi(args[1]) : 5); return 1;
    }

    if (strcmp(args[0], "mkdir") == 0) {
        if (args[1]) mkdir(args[1], 0755); else printf("Usage: mkdir [dir]\n"); return 1;
    }

    if (strcmp(args[0], "rmdir") == 0) {
        if (args[1]) { if (rmdir(args[1]) < 0) perror("rmdir"); }
        else { printf("Usage: rmdir [dir]\n"); return 1; }
    }

    if (strcmp(args[0], "create_file") == 0) {
        if (args[1]) {
            FILE *f = fopen(args[1], "w");
            if (f) { fclose(f); printf("Created: %s\n", args[1]); } else perror("create_file");
        } else printf("Usage: create_file [filename]\n");
        return 1;
    }

    if (strcmp(args[0], "numbered_cat") == 0) {
        if (!args[1]) { printf("Usage: numbered_cat [file]\n"); return 1; }
        FILE *f = fopen(args[1], "r"); if (!f) { perror("numbered_cat"); return 1; }
        char buf[1024]; int n = 1;
        while (fgets(buf, sizeof(buf), f)) printf("%4d  %s", n++, buf);
        fclose(f); return 1;
    }

    if (strcmp(args[0], "head") == 0) {
        if (!args[1] || !args[2]) { printf("Usage: head [n] [file]\n"); return 1; }
        int lines = atoi(args[1]);
        FILE *f = fopen(args[2], "r"); if (!f) { perror("head"); return 1; }
        char buf[1024]; int count = 0;
        while (fgets(buf, sizeof(buf), f) && count++ < lines) printf("%s", buf);
        fclose(f); return 1;
    }

    if (strcmp(args[0], "tail") == 0) {
        if (!args[1] || !args[2]) { printf("Usage: tail [n] [file]\n"); return 1; }
        int want = atoi(args[1]);
        FILE **ring = calloc(want, sizeof(FILE *));
        char buf[1024]; int total = 0;
        while (fgets(buf, sizeof(buf), stdin)) {
            int slot = total % want;
            free((void *)ring[slot]);
            ring[slot] = (FILE *)strdup(buf);
            total++;
        }
        for (int i = 0; i < total; i++) printf("%s", (char *)ring[i]);
        free(ring); return 1;
    }

    if (strcmp(args[0], "copy") == 0 || strcmp(args[0], "cp") == 0) {
        if (!args[1] || !args[2]) { printf("Usage: copy [src] [dst]\n"); return 1; }
        FILE *s = fopen(args[1], "rb"), *d = fopen(args[2], "wb");
        if (!s || !d) { perror("copy"); if(s)fclose(s); if(d)fclose(d); return 1; }
        int c; while ((c = fgetc(s)) != EOF) fputc(c, d);
        fclose(s); fclose(d); printf("Copied.\n"); return 1;
    }

    if (strcmp(args[0], "move") == 0 || strcmp(args[0], "mv") == 0) {
        if (!args[1] || !args[2]) { printf("Usage: move [src] [dst]\n"); return 1; }
        if (rename(args[1], args[2]) < 0) perror("move");
        return 1;
    }

    if (strcmp(args[0], "rm") == 0 || strcmp(args[0], "remove") == 0) {
        if (!args[1]) { printf("Usage: rm [file]\n"); return 1; }
        if (remove(args[1]) < 0) perror("rm");
        return 1;
    }

    if (strcmp(args[0], "grep") == 0) {
        if (!args[1] || !args[2]) { printf("Usage: grep [pattern] [file]\n"); return 1; }
        char cmd[512]; snprintf(cmd, sizeof(cmd), "grep --color=auto \"%s\" \"%s\"", args[1], args[2]);
        system(cmd);
        return 1;
    }

    if (strcmp(args[0], "word_count") == 0) {
        if (args[1]) { char cmd[512]; snprintf(cmd, sizeof(cmd), "wc -w \"%s\"", args[1]); system(cmd); }
        else { system("ls | wc -l"); }
        return 1;
    }

    if (strcmp(args[0], "append_to_file") == 0) {
        if (!args[1]) { printf("Usage: append_to_file [file]\n"); return 1; }
        FILE *f = fopen(args[1], "a"); if (!f) { perror("append_to_file"); return 1; }
        char buf[1024]; printf("Enter text (Ctrl+D to finish):\n");
        while (fgets(buf, sizeof(buf), stdin)) fputs(buf, f);
        fclose(f); return 1;
    }

    if (strcmp(args[0], "count_file") == 0) {
        if (args[1]) { char cmd[256]; snprintf(cmd, sizeof(cmd), "ls *%s 2>/dev/null | wc -l", args[1]); system(cmd); }
        else system("ls -p | grep -v / | wc -l");
        return 1;
    }

    if (strcmp(args[0], "count_nullfile") == 0) { system("find . -type f -empty | wc -l"); return 1; }

    if (strcmp(args[0], "man") == 0 || strcmp(args[0], "manual") == 0) {
        if (!args[1]) { printf("Usage: man [command]\n"); return 1; }
        char cmd[256]; snprintf(cmd, sizeof(cmd), "man %s", args[1]);
        system(cmd); return 1;
    }

    if (strcmp(args[0], "install") == 0) {
        if (!args[1]) { printf("Usage: install [package]\n"); return 1; }
        char cmd[256]; snprintf(cmd, sizeof(cmd), "sudo apt install -y %s", args[1]);
        system(cmd); return 1;
    }

    if (strcmp(args[0], "update") == 0) { system("sudo apt update && sudo apt upgrade -y"); return 1; }

    return 0;
}

int main() {
    signal(SIGCHLD, sigchld_handler);
    signal(SIGINT,  SIG_IGN);

    init_shell();

    char input[SHELL_MAX_INPUT];

    while (1) {
        print_prompt();

        char *line = readline("");
        if (!line) { printf("\nGoodbye!\n"); break; }
        if (strlen(line) == 0) { free(line); continue; }
        add_history(line);
        strncpy(input, line, SHELL_MAX_INPUT - 1);
        free(line);

        int len = strlen(input);
        while (len > 0 && (input[len-1]==' '||input[len-1]=='\n'))
            input[--len] = '\0';

        int background = 0;
        if (len > 0 && input[len-1] == '&') {
            background = 1;
            input[--len] = '\0';
            while (len > 0 && input[len-1]==' ') input[--len] = '\0';
        }

        char *pipe_pos = strchr(input, '|');
        if (pipe_pos) {
            *pipe_pos = '\0';
            char *left  = input;
            char *right = pipe_pos + 1;
            while (*right == ' ') right++;
            char *end = left + strlen(left) - 1;
            while (end > left && *end == ' ') *end-- = '\0';
            char *args1[MAX_ARGS], *args2[MAX_ARGS];
            parse_args(left,  args1);
            parse_args(right, args2);
            exec_pipe(args1, args2);
            continue;
        }

        char *args[MAX_ARGS];
        parse_args(input, args);
        if (!args[0]) continue;

        if (!run_builtin(args))
            exec_command(args, background);
    }

    return 0;
}
