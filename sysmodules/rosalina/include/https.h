#pragma once

#include <3ds/types.h>
#include "bearssl.h"

#define HTTPS_URL_SIZE      2048
#define HTTPS_LINE_SIZE     3072
#define HTTPS_DNS_SIZE      0x1A88
#define HTTPS_OUTPUT_SIZE   2048

typedef enum HttpsError
{
    HTTPS_OK = 0,
    HTTPS_CANCELED,
    HTTPS_BAD_URL,
    HTTPS_NO_NETWORK,
    HTTPS_NO_HOST,
    HTTPS_NO_CONNECTION,
    HTTPS_NO_RANDOM,
    HTTPS_BAD_CERTIFICATE,
    HTTPS_TLS_FAILED,
    HTTPS_TIMEOUT,
    HTTPS_DISCONNECTED,
    HTTPS_BAD_RESPONSE,
    HTTPS_SINK_FAILED,
} HttpsError;

typedef bool (*HttpsSink)(void *arg, const u8 *data, u32 size);

typedef struct HttpsWork
{
    br_ssl_client_context   client;
    br_x509_minimal_context x509;
    u8                      input[BR_SSL_BUFSIZE_INPUT];
    u8                      output[HTTPS_OUTPUT_SIZE + 85];
    u8                      dns[HTTPS_DNS_SIZE];
    char                    request[HTTPS_URL_SIZE + 256];
    char                    line[HTTPS_LINE_SIZE];
    char                    host[128];
} HttpsWork;

typedef struct HttpsResponse
{
    u32     status;
    bool    hasLength;
    u32     length;
    u32     received;
    int     tlsError;
    char    location[HTTPS_URL_SIZE];
} HttpsResponse;

extern const br_x509_trust_anchor   httpsRoots[];
extern const u32                    httpsRootCount;

HttpsError  Https_Get(HttpsWork *work, const char *url, HttpsResponse *response, HttpsSink sink, void *arg, const volatile bool *cancel);
