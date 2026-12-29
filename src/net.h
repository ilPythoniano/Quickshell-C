// net: HTTP(S) and file downloads through libcurl, which is loaded on first use.
#pragma once
#include <stdbool.h>
#include <stddef.h>
typedef struct NetReq NetReq;
typedef struct NetReply { int status; const char* headers; const void* data; size_t len; const char* error; /* NULL: a reply arrived */ const char* url; /* after redirects */ } NetReply;
typedef void (*NetFn)(void* ud, const NetReply* r); // main thread, never from within net_start; called once
// headers: "Name: value\n..." or NULL. body may be NULL. At most `limit` bytes are accepted (0: 64 MiB).
NetReq* net_start(const char* method, const char* url, const char* headers, const void* body, size_t len, size_t limit, NetFn fn, void* ud);
void net_cancel(NetReq* r); // until fn has been called
