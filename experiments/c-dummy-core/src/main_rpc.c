/**
 * @file main_rpc.c
 * @brief Entry point for the real experimental C JSON-RPC 2.0 server
 *        (deltachat-rpc-server / dcp_rpc_server compatible with DeltaGram).
 */
#define _POSIX_C_SOURCE 200809L

#include "dcp_jsonrpc.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc >= 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0)) {
        fprintf(stdout, "%s\n", DCP_RPC_VERSION_STR);
        return 0;
    }

    signal(SIGPIPE, SIG_IGN);
    const char *accounts_dir = getenv("DC_ACCOUNTS_PATH");
    if (!accounts_dir || !accounts_dir[0]) accounts_dir = "accounts";

    dcp_rpc_server_t *srv = (dcp_rpc_server_t *)calloc(1U, sizeof(dcp_rpc_server_t));
    if (!srv) {
        fprintf(stderr, "[rpc] out of memory\n");
        return 1;
    }
    dcp_rpc_server_init(srv, accounts_dir);
    int rc = dcp_rpc_server_run_stdio(srv);
    dcp_rpc_server_free(srv);
    free(srv);
    return rc;
}
