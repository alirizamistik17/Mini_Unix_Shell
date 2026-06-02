#define _POSIX_C_SOURCE 200809L
#include "parser.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* ============================================================
 *  Circular Buffer History
 * ============================================================ */

void history_init(History *h) {
  for (int i = 0; i < HISTORY_SIZE; i++)
    h->entries[i] = NULL;
  h->head = 0;
  h->count = 0;
}

void history_add(History *h, const char *cmd) {
  if (h->entries[h->head])
    free(h->entries[h->head]);
  h->entries[h->head] = strdup(cmd);
  if (!h->entries[h->head]) {
    perror("strdup");
    return;
  }
  h->head = (h->head + 1) % HISTORY_SIZE;
  if (h->count < HISTORY_SIZE)
    h->count++;
}

void history_print(const History *h) {
  if (h->count == 0) {
    printf("Gecmis bos.\n");
    return;
  }
  int start = (h->count < HISTORY_SIZE) ? 0 : h->head;
  for (int i = 0; i < h->count; i++) {
    int idx = (start + i) % HISTORY_SIZE;
    printf("  %d  %s\n", i + 1, h->entries[idx]);
  }
}

void history_free(History *h) {
  for (int i = 0; i < HISTORY_SIZE; i++) {
    if (h->entries[i]) {
      free(h->entries[i]);
      h->entries[i] = NULL;
    }
  }
  h->head = 0;
  h->count = 0;
}

/* ============================================================
 *  AST Parser
 * ============================================================ */

static char **tokenize(const char *line) {
    /* Basit bir tokenizer: operatörlerin etrafina bosluk ekleyip strtok yapar. */
    char *padded = malloc(strlen(line) * 3 + 1);
    if(!padded) return NULL;
    
    int j = 0;
    for(int i = 0; line[i] != '\0'; i++) {
        if(line[i] == '&' && line[i+1] == '&') {
            padded[j++] = ' '; padded[j++] = '&'; padded[j++] = '&'; padded[j++] = ' ';
            i++;
        } else if(line[i] == '|' && line[i+1] == '|') {
            padded[j++] = ' '; padded[j++] = '|'; padded[j++] = '|'; padded[j++] = ' ';
            i++;
        } else if(line[i] == '>' && line[i+1] == '>') {
            padded[j++] = ' '; padded[j++] = '>'; padded[j++] = '>'; padded[j++] = ' ';
            i++;
        } else if(line[i] == '|' || line[i] == '<' || line[i] == '>') {
            padded[j++] = ' '; padded[j++] = line[i]; padded[j++] = ' ';
        } else {
            padded[j++] = line[i];
        }
    }
    padded[j] = '\0';
    
    char **tokens = malloc(sizeof(char*) * MAX_ARGS);
    int idx = 0;
    char *tok = strtok(padded, " \t\n");
    while(tok && idx < MAX_ARGS - 1) {
        tokens[idx++] = strdup(tok);
        tok = strtok(NULL, " \t\n");
    }
    tokens[idx] = NULL;
    free(padded);
    return tokens;
}

static void free_token_array(char **tokens) {
    if(!tokens) return;
    for(int i=0; tokens[i]; i++) free(tokens[i]);
    free(tokens);
}

Command *parse_simple_command(char **tokens, int start, int end) {
    Command *cmd = calloc(1, sizeof(Command));
    cmd->type = CMD_SIMPLE;
    cmd->args = calloc((end - start + 1), sizeof(char*));
    
    int arg_idx = 0;
    for(int i = start; i < end; i++) {
        if(strcmp(tokens[i], "<") == 0) {
            if(i + 1 < end) cmd->redirect_in = strdup(tokens[++i]);
        } else if(strcmp(tokens[i], ">") == 0) {
            if(i + 1 < end) {
                cmd->redirect_out = strdup(tokens[++i]);
                cmd->append_out = 0;
            }
        } else if(strcmp(tokens[i], ">>") == 0) {
            if(i + 1 < end) {
                cmd->redirect_out = strdup(tokens[++i]);
                cmd->append_out = 1;
            }
        } else if(strcmp(tokens[i], "&") == 0 && i == end - 1) {
            cmd->background = 1;
        } else {
            cmd->args[arg_idx++] = strdup(tokens[i]);
        }
    }
    cmd->args[arg_idx] = NULL;
    
    if(arg_idx == 0) { // bos komut
        free_command(cmd);
        return NULL;
    }
    return cmd;
}

static Command *parse_pipeline(char **tokens, int start, int end) {
    // Pipe önceligi mantiksal operatörlerden daha yüksektir.
    // Sagdan sola dogru ara (pipe icin genelde soldan saga baglanir ama recursion icin sagdan aranabilir)
    // Left-associative pipe: son pipe'i bul
    int pipe_idx = -1;
    for(int i = end - 1; i >= start; i--) {
        if(strcmp(tokens[i], "|") == 0) {
            pipe_idx = i;
            break;
        }
    }
    
    if(pipe_idx != -1) {
        Command *cmd = calloc(1, sizeof(Command));
        cmd->type = CMD_PIPE;
        cmd->left = parse_pipeline(tokens, start, pipe_idx);
        cmd->right = parse_simple_command(tokens, pipe_idx + 1, end);
        return cmd;
    }
    
    return parse_simple_command(tokens, start, end);
}

static Command *parse_logical(char **tokens, int start, int end) {
    // Left-associative: && ve || en düsük önceliklidir, en son çalisirlar.
    // Bu yüzden agacin tepesine cikmalari gerekir, en sagdaki operatörü ariyoruz.
    int op_idx = -1;
    CommandType op_type = CMD_SIMPLE;
    
    for(int i = end - 1; i >= start; i--) {
        if(strcmp(tokens[i], "&&") == 0) {
            op_idx = i;
            op_type = CMD_AND;
            break;
        } else if(strcmp(tokens[i], "||") == 0) {
            op_idx = i;
            op_type = CMD_OR;
            break;
        }
    }
    
    if(op_idx != -1) {
        Command *cmd = calloc(1, sizeof(Command));
        cmd->type = op_type;
        cmd->left = parse_logical(tokens, start, op_idx);
        cmd->right = parse_pipeline(tokens, op_idx + 1, end);
        return cmd;
    }
    
    return parse_pipeline(tokens, start, end);
}

Command *parse_command_line(char *line) {
    if(!line || strlen(line) == 0) return NULL;
    char **tokens = tokenize(line);
    if(!tokens) return NULL;
    
    int count = 0;
    while(tokens[count]) count++;
    
    if(count == 0) {
        free_token_array(tokens);
        return NULL;
    }
    
    Command *cmd = parse_logical(tokens, 0, count);
    free_token_array(tokens);
    return cmd;
}

void free_command(Command *cmd) {
    if(!cmd) return;
    
    if(cmd->type == CMD_SIMPLE) {
        if(cmd->args) {
            for(int i=0; cmd->args[i]; i++) free(cmd->args[i]);
            free(cmd->args);
        }
        if(cmd->redirect_in) free(cmd->redirect_in);
        if(cmd->redirect_out) free(cmd->redirect_out);
    } else {
        free_command(cmd->left);
        free_command(cmd->right);
    }
    free(cmd);
}
