#ifndef PARSER_H
#define PARSER_H

#define MAX_ARGS 64
#define MAX_INPUT 1024
#define HISTORY_SIZE 10

/* --- Circular Buffer History --- */

typedef struct {
  char *entries[HISTORY_SIZE];
  int head;
  int count;
} History;

void history_init(History *h);
void history_add(History *h, const char *cmd);
void history_print(const History *h);
void history_free(History *h);

/* --- AST (Abstract Syntax Tree) Nodes --- */

typedef enum {
  CMD_SIMPLE,
  CMD_PIPE,
  CMD_AND,
  CMD_OR
} CommandType;

typedef struct Command {
  CommandType type;
  
  /* Sadece CMD_SIMPLE için */
  char **args;
  char *redirect_in;
  char *redirect_out;
  int append_out;
  int background;

  /* CMD_PIPE, CMD_AND, CMD_OR için */
  struct Command *left;
  struct Command *right;
} Command;

/* Verilen stringi AST'ye dönüştürür */
Command *parse_command_line(char *line);

/* AST belleğini serbest bırakır */
void free_command(Command *cmd);

#endif /* PARSER_H */
