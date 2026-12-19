/**
 * @file main_rpc.c
 * @brief Newline-delimited JSON-RPC 2.0 stdio server for the experimental C core.
 */
#define _POSIX_C_SOURCE 200809L

#include "dcp_jsonrpc.h"

#include <stdio.h>
#include <stdlib.h>

int main(void) {
    dcp_rpc_state_t st;
    dcp_rpc_init(&st);

    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    dcp_buf_t resp;
    dcp_buf_init(&resp);

    while ((len = getline(&line, &cap, stdin)) >= 0) {
        if (len == 0 || (len == 1 && line[0] == '\n')) continue;
        dcp_rpc_handle_line(&st, line, &resp);
        fprintf(stdout, "%s\n", dcp_buf_cstr(&resp));
        fflush(stdout);
    }

    dcp_buf_free(&resp);
    free(line);
    dcp_rpc_free(&st);
    return 0;
}
