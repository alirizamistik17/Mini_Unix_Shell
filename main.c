#define _POSIX_C_SOURCE 200809L
#include "parser.h"
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <readline/readline.h>
#include <readline/history.h>

/* ============================================================
 *  Global Değişkenler
 * ============================================================ */

static pthread_mutex_t history_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;
static FILE *log_fp = NULL;

/* ============================================================
 *  Loglama Fonksiyonları
 * ============================================================ */

static void log_init(void) {
  log_fp = fopen("shell.log", "a");
  if (!log_fp)
    fprintf(stderr, "minishell: uyari: shell.log acilamadi\n");
}

static void log_write(const char *fmt, ...) {
  if (!log_fp) return;
  pthread_mutex_lock(&log_mutex);
  time_t now = time(NULL);
  struct tm *tm_info = localtime(&now);
  char timestamp[64];
  strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", tm_info);
  fprintf(log_fp, "[%s] ", timestamp);
  va_list args;
  va_start(args, fmt);
  vfprintf(log_fp, fmt, args);
  va_end(args);
  fprintf(log_fp, "\n");
  fflush(log_fp);
  pthread_mutex_unlock(&log_mutex);
}

static void log_close(void) {
  if (log_fp) {
    log_write("Shell kapatiliyor");
    fclose(log_fp);
    log_fp = NULL;
  }
}

static double elapsed_ms(struct timespec *start, struct timespec *end) {
  double secs = (double)(end->tv_sec - start->tv_sec);
  double nsecs = (double)(end->tv_nsec - start->tv_nsec);
  return secs * 1000.0 + nsecs / 1000000.0;
}

/* ============================================================
 *  Sinyal Yakalayıcılar
 * ============================================================ */

static void sigchld_handler(int sig) {
  (void)sig;
  while (waitpid(-1, NULL, WNOHANG) > 0);
}

/* ============================================================
 *  AST Çalıştırma (Execution)
 * ============================================================ */

int execute_ast(Command *cmd, History *hist);

static int builtin_cd(char **args) {
  const char *path = args[1];
  if (!path) {
    path = getenv("HOME");
    if (!path) {
      fprintf(stderr, "cd: HOME ortam degiskeni ayarlanmamis\n");
      return 1;
    }
  }
  if (chdir(path) != 0) {
    perror("cd");
    log_write("HATA: cd '%s' basarisiz", path);
    return 1;
  }
  log_write("Built-in: cd '%s'", path);
  return 0;
}

static int check_and_run_builtin(Command *cmd, History *hist, int *is_builtin) {
  if (!cmd->args || !cmd->args[0]) {
    *is_builtin = 1;
    return 0;
  }
  
  if (strcmp(cmd->args[0], "exit") == 0) {
    log_write("Built-in: exit");
    exit(0); // Exit immediately
  }
  
  if (strcmp(cmd->args[0], "cd") == 0) {
    *is_builtin = 1;
    return builtin_cd(cmd->args);
  }
  
  if (strcmp(cmd->args[0], "history") == 0) {
    *is_builtin = 1;
    pthread_mutex_lock(&history_mutex);
    history_print(hist);
    pthread_mutex_unlock(&history_mutex);
    log_write("Built-in: history");
    return 0;
  }
  
  *is_builtin = 0;
  return -1;
}

static void setup_redirections(Command *cmd) {
    if(cmd->redirect_in) {
        int fd = open(cmd->redirect_in, O_RDONLY);
        if(fd < 0) { perror("open"); exit(EXIT_FAILURE); }
        dup2(fd, STDIN_FILENO);
        close(fd);
    }
    if(cmd->redirect_out) {
        int flags = O_WRONLY | O_CREAT | (cmd->append_out ? O_APPEND : O_TRUNC);
        int fd = open(cmd->redirect_out, flags, 0644);
        if(fd < 0) { perror("open"); exit(EXIT_FAILURE); }
        dup2(fd, STDOUT_FILENO);
        close(fd);
    }
}

static int execute_simple(Command *cmd, History *hist) {
    int is_builtin = 0;
    int builtin_status = check_and_run_builtin(cmd, hist, &is_builtin);
    if(is_builtin) return builtin_status;

    struct timespec t_start, t_end;
    clock_gettime(CLOCK_MONOTONIC, &t_start);

    pid_t pid = fork();
    if(pid < 0) {
        perror("fork");
        return 1;
    }

    if(pid == 0) {
        // Child process: Sinyalleri varsayılana döndür (Ctrl+C child'ı öldürebilsin)
        signal(SIGINT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        
        setup_redirections(cmd);
        
        execvp(cmd->args[0], cmd->args);
        fprintf(stderr, "minishell: komut bulunamadi: %s\n", cmd->args[0]);
        exit(EXIT_FAILURE);
    }

    if(cmd->background) {
        printf("[Arka plan] PID %d\n", pid);
        log_write("Arka plan: '%s' (PID %d)", cmd->args[0], pid);
        return 0; // background process doesn't block && / ||
    } else {
        int status;
        waitpid(pid, &status, 0);

        clock_gettime(CLOCK_MONOTONIC, &t_end);
        double ms = elapsed_ms(&t_start, &t_end);
        
        int exit_status = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
        
        printf("[Süre: %.2f ms]\n", ms);
        log_write("Komut: '%s' tamamlandi (%.2f ms, cikis: %d)", cmd->args[0], ms, exit_status);
        
        return exit_status;
    }
}

static int execute_pipe_ast(Command *cmd, History *hist) {
    int pipe_fd[2];
    if (pipe(pipe_fd) == -1) { perror("pipe"); return 1; }

    pid_t left_pid = fork();
    if (left_pid == 0) {
        signal(SIGINT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        dup2(pipe_fd[1], STDOUT_FILENO);
        close(pipe_fd[0]);
        close(pipe_fd[1]);
        exit(execute_ast(cmd->left, hist));
    }

    pid_t right_pid = fork();
    if (right_pid == 0) {
        signal(SIGINT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        dup2(pipe_fd[0], STDIN_FILENO);
        close(pipe_fd[0]);
        close(pipe_fd[1]);
        exit(execute_ast(cmd->right, hist));
    }

    close(pipe_fd[0]);
    close(pipe_fd[1]);

    int status;
    waitpid(left_pid, NULL, 0);
    waitpid(right_pid, &status, 0);

    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

int execute_ast(Command *cmd, History *hist) {
    if(!cmd) return 0;
    
    if(cmd->type == CMD_AND) {
        int status = execute_ast(cmd->left, hist);
        if(status == 0) return execute_ast(cmd->right, hist);
        return status;
    }
    if(cmd->type == CMD_OR) {
        int status = execute_ast(cmd->left, hist);
        if(status != 0) return execute_ast(cmd->right, hist);
        return status;
    }
    if(cmd->type == CMD_PIPE) {
        return execute_pipe_ast(cmd, hist);
    }
    if(cmd->type == CMD_SIMPLE) {
        return execute_simple(cmd, hist);
    }
    return 1;
}

/* ============================================================
 *  Otomatik Tamamlama (Auto-completion)
 * ============================================================ */

static char *command_generator(const char *text, int state) {
    static int list_index, len;
    // Otomatik tamamlanacak komutların listesi
    char *builtins[] = {"cd", "exit", "history", "ls", "grep", "cat", "echo", "pwd", "clear", "mkdir", "rm", NULL};

    if (!state) {
        list_index = 0;
        len = strlen(text);
    }

    while (builtins[list_index]) {
        char *name = builtins[list_index];
        list_index++;
        if (strncmp(name, text, len) == 0) {
            return strdup(name);
        }
    }
    return NULL;
}

static char **custom_completion(const char *text, int start, int end) {
    // Eger komut eşleşmesi bulunamazsa, standart dosya tamamlama (filename completion) devrede kalır
    rl_attempted_completion_over = 0; 
    return rl_completion_matches(text, command_generator);
}

/* ============================================================
 *  Ana Shell Döngüsü
 * ============================================================ */

int main(void) {
  History hist;
  history_init(&hist);
  log_init();
  log_write("Shell baslatildi (PID %d)", getpid());

  // Parent shell sinyalleri yoksayıyor
  signal(SIGINT, SIG_IGN);
  signal(SIGTSTP, SIG_IGN);

  struct sigaction sa;
  sa.sa_handler = sigchld_handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
  if (sigaction(SIGCHLD, &sa, NULL) == -1) {
    perror("sigaction");
    exit(EXIT_FAILURE);
  }

  // Readline Tab (Sekme) ile Otomatik Tamamlama Entegrasyonu
  rl_attempted_completion_function = custom_completion;

  char *input;
  while (1) {
    char cwd[1024];
    char prompt[1080];
    if (getcwd(cwd, sizeof(cwd)) != NULL)
      snprintf(prompt, sizeof(prompt), "minishell:%s$ ", cwd);
    else
      snprintf(prompt, sizeof(prompt), "minishell$ ");

    input = readline(prompt);

    if (!input) {
      printf("\n");
      break; // EOF (Ctrl+D)
    }

    if (strlen(input) > 0) {
      add_history(input); // Readline history (Yön tuşları)
      pthread_mutex_lock(&history_mutex);
      history_add(&hist, input); // Proje history'si
      pthread_mutex_unlock(&history_mutex);
      
      log_write("Girdi: '%s'", input);

      Command *ast = parse_command_line(input);
      if(ast) {
          execute_ast(ast, &hist);
          free_command(ast);
      }
    }

    free(input);
  }

  pthread_mutex_lock(&history_mutex);
  history_free(&hist);
  pthread_mutex_unlock(&history_mutex);
  pthread_mutex_destroy(&history_mutex);

  log_close();
  pthread_mutex_destroy(&log_mutex);

  printf("minishell: Cikis yapiliyor...\n");
  return 0;
}
