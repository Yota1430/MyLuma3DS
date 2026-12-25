#include <3ds.h>
#include <arpa/inet.h>
#include <poll.h>
#include <string.h>
#include "fmt.h"
#include "https.h"
#include "minisoc.h"

#define WAIT_STEP_MS        10
#define ADDRESS_TIMEOUT_MS  10000
#define CONNECT_TIMEOUT_MS  15000
#define IDLE_TIMEOUT_MS     20000
#define SOCKET_CHUNK_SIZE   0x1000
#define HEADER_MAX_SIZE     0x10000

typedef enum ParseState
{
    PARSE_STATUS,
    PARSE_HEADERS,
    PARSE_BODY,
    PARSE_DONE,
} ParseState;

typedef struct Connection
{
    HttpsWork              *work;
    HttpsResponse          *response;
    HttpsSink               sink;
    void                   *arg;
    const volatile bool    *cancel;
    int                     fd;
    ParseState              state;
    u32                     lineSize;
    u32                     headerSize;
    u32                     requestSize;
    u32                     requestSent;
} Connection;

static const u16 g_suites[] =
{
    BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
};

static u64      GetTimeMs(void)
{
    return svcGetSystemTick() * 1000 / SYSCLOCK_ARM11;
}

static bool     IsCanceled(const Connection *connection)
{
    return *connection->cancel;
}

static int      IgnoreClock(void *arg, u32 notBeforeDays, u32 notBeforeSeconds, u32 notAfterDays, u32 notAfterSeconds)
{
    (void)arg;
    (void)notBeforeDays;
    (void)notBeforeSeconds;
    (void)notAfterDays;
    (void)notAfterSeconds;
    return 0;
}

static bool     SetUpTls(HttpsWork *work)
{
    br_ssl_engine_context   *engine = &work->client.eng;
    br_x509_minimal_context *x509 = &work->x509;
    u8                      seed[32];
    Result                  res;

    br_ssl_client_zero(&work->client);
    br_ssl_engine_set_versions(engine, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(engine, g_suites, sizeof(g_suites) / sizeof(g_suites[0]));
    br_ssl_engine_add_flags(engine, BR_OPT_NO_RENEGOTIATION);
    br_ssl_engine_set_prf_sha256(engine, &br_tls12_sha256_prf);
    br_ssl_engine_set_ec(engine, &br_ec_prime_i31);
    br_ssl_engine_set_ecdsa(engine, &br_ecdsa_i31_vrfy_asn1);
    br_ssl_engine_set_rsavrfy(engine, &br_rsa_i31_pkcs1_vrfy);
    br_ssl_engine_set_gcm(engine, &br_sslrec_in_gcm_vtable, &br_sslrec_out_gcm_vtable);
    br_ssl_engine_set_aes_ctr(engine, &br_aes_ct_ctr_vtable);
    br_ssl_engine_set_ghash(engine, &br_ghash_ctmul32);
    br_ssl_engine_set_chapol(engine, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
    br_ssl_engine_set_chacha20(engine, &br_chacha20_ct_run);
    br_ssl_engine_set_poly1305(engine, &br_poly1305_ctmul32_run);

    br_x509_minimal_init(x509, &br_sha256_vtable, httpsRoots, httpsRootCount);
    br_x509_minimal_set_rsa(x509, &br_rsa_i31_pkcs1_vrfy);
    br_x509_minimal_set_ecdsa(x509, &br_ec_prime_i31, &br_ecdsa_i31_vrfy_asn1);
    br_x509_minimal_set_time_callback(x509, NULL, &IgnoreClock);

    br_ssl_engine_set_hash(engine, br_sha256_ID, &br_sha256_vtable);
    br_ssl_engine_set_hash(engine, br_sha384_ID, &br_sha384_vtable);
    br_ssl_engine_set_hash(engine, br_sha512_ID, &br_sha512_vtable);
    br_x509_minimal_set_hash(x509, br_sha256_ID, &br_sha256_vtable);
    br_x509_minimal_set_hash(x509, br_sha384_ID, &br_sha384_vtable);
    br_x509_minimal_set_hash(x509, br_sha512_ID, &br_sha512_vtable);
    br_ssl_engine_set_x509(engine, &x509->vtable);
    br_ssl_engine_set_buffers_bidi(engine, work->input, sizeof(work->input), work->output, sizeof(work->output));

    res = psInit();
    if (R_FAILED(res))
        return false;
    res = PS_GenerateRandomBytes(seed, sizeof(seed));
    psExit();
    if (R_FAILED(res))
        return false;
    br_ssl_engine_inject_entropy(engine, seed, sizeof(seed));
    memset(seed, 0, sizeof(seed));
    return br_ssl_client_reset(&work->client, work->host, 0) != 0;
}

static HttpsError   ParseUrl(HttpsWork *work, const char *url, u32 *requestSize)
{
    static const char   scheme[] = "https://";
    const char         *host = url + sizeof(scheme) - 1;
    const char         *path;
    u32                 hostSize;

    if (strncmp(url, scheme, sizeof(scheme) - 1) != 0 || strlen(url) >= HTTPS_URL_SIZE)
        return HTTPS_BAD_URL;
    path = strchr(host, '/');
    if (path == NULL)
        return HTTPS_BAD_URL;
    hostSize = (u32)(path - host);
    if (hostSize == 0 || hostSize >= sizeof(work->host))
        return HTTPS_BAD_URL;
    for (const char *c = url; *c != 0; ++c)
        if ((u8)*c <= ' ' || (u8)*c >= 0x7F)
            return HTTPS_BAD_URL;
    for (u32 i = 0; i < hostSize; ++i)
    {
        char c = host[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-'))
            return HTTPS_BAD_URL;
    }
    memcpy(work->host, host, hostSize);
    work->host[hostSize] = 0;

    strcpy(work->request, "GET ");
    strcat(work->request, path);
    strcat(work->request, " HTTP/1.1\r\nHost: ");
    strcat(work->request, work->host);
    strcat(work->request, "\r\nUser-Agent: MyLuma3DS\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");
    *requestSize = strlen(work->request);
    return HTTPS_OK;
}

static HttpsError   Connect(Connection *connection)
{
    struct sockaddr_in  address = {0};
    struct pollfd       pfd;
    u64                 start = GetTimeMs();
    u32                 ip;

    while (socGethostid() == 0 || socGethostid() == -1)
    {
        if (IsCanceled(connection))
            return HTTPS_CANCELED;
        if (GetTimeMs() - start > ADDRESS_TIMEOUT_MS)
            return HTTPS_NO_NETWORK;
        svcSleepThread(100 * 1000 * 1000LL);
    }

    if (socGetHostByName(connection->work->host, connection->work->dns, HTTPS_DNS_SIZE, &ip) < 0)
        return HTTPS_NO_HOST;
    if (IsCanceled(connection))
        return HTTPS_CANCELED;

    connection->fd = socSocket(AF_INET, SOCK_STREAM, 0);
    if (connection->fd < 0 || socSetNonBlocking(connection->fd) < 0)
        return HTTPS_NO_CONNECTION;

    address.sin_family = AF_INET;
    address.sin_port = htons(443);
    address.sin_addr.s_addr = ip;
    socConnect(connection->fd, (struct sockaddr *)&address, sizeof(address));

    start = GetTimeMs();
    for (;;)
    {
        if (IsCanceled(connection))
            return HTTPS_CANCELED;
        pfd.fd = connection->fd;
        pfd.events = POLLOUT;
        if (socPoll(&pfd, 1, 0) < 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
            return HTTPS_NO_CONNECTION;
        if ((pfd.revents & POLLOUT) != 0)
            return HTTPS_OK;
        if (GetTimeMs() - start > CONNECT_TIMEOUT_MS)
            return HTTPS_NO_CONNECTION;
        svcSleepThread(WAIT_STEP_MS * 1000 * 1000LL);
    }
}

static bool     ParseNumber(const char *text, u32 *out)
{
    u32 value = 0;

    if (*text < '0' || *text > '9')
        return false;
    for (; *text >= '0' && *text <= '9'; ++text)
    {
        if (value > (0x7FFFFFFF - 9) / 10)
            return false;
        value = value * 10 + (u32)(*text - '0');
    }
    *out = value;
    return *text == 0 || *text == ' ';
}

static const char   *GetHeader(const char *line, const char *name)
{
    u32 size = strlen(name);

    if (strncasecmp(line, name, size) != 0 || line[size] != ':')
        return NULL;
    for (line += size + 1; *line == ' ' || *line == '\t'; ++line);
    return line;
}

static HttpsError   ParseLine(Connection *connection)
{
    HttpsResponse  *response = connection->response;
    const char     *line = connection->work->line;
    const char     *value;

    if (connection->state == PARSE_STATUS)
    {
        if (strncmp(line, "HTTP/1.", 7) != 0 || strlen(line) < 12 || line[8] != ' ' || !ParseNumber(line + 9, &response->status))
            return HTTPS_BAD_RESPONSE;
        connection->state = PARSE_HEADERS;
        return HTTPS_OK;
    }

    if (*line == 0)
    {
        connection->state = PARSE_BODY;
        if (response->status != 200)
            connection->state = PARSE_DONE;
        else if (!response->hasLength)
            return HTTPS_BAD_RESPONSE;
        else if (response->length == 0)
            connection->state = PARSE_DONE;
        return HTTPS_OK;
    }

    if ((value = GetHeader(line, "Content-Length")) != NULL)
    {
        if (response->hasLength || !ParseNumber(value, &response->length))
            return HTTPS_BAD_RESPONSE;
        response->hasLength = true;
    }
    else if ((value = GetHeader(line, "Location")) != NULL)
    {
        if (strlen(value) >= sizeof(response->location))
            return HTTPS_BAD_RESPONSE;
        strcpy(response->location, value);
    }
    else if (GetHeader(line, "Transfer-Encoding") != NULL && response->status == 200)
        return HTTPS_BAD_RESPONSE;
    return HTTPS_OK;
}

static HttpsError   ParseData(Connection *connection, const u8 *data, u32 size)
{
    HttpsResponse  *response = connection->response;
    char           *line = connection->work->line;

    while (size != 0 && connection->state < PARSE_BODY)
    {
        char        c = (char)*data++;
        HttpsError  error;

        --size;
        if (++connection->headerSize > HEADER_MAX_SIZE)
            return HTTPS_BAD_RESPONSE;
        if (c != '\n')
        {
            if (c == 0)
                return HTTPS_BAD_RESPONSE;
            if (connection->lineSize < HTTPS_LINE_SIZE - 1)
                line[connection->lineSize++] = c;
            continue;
        }
        if (connection->lineSize != 0 && line[connection->lineSize - 1] == '\r')
            --connection->lineSize;
        line[connection->lineSize] = 0;
        connection->lineSize = 0;
        error = ParseLine(connection);
        if (error != HTTPS_OK)
            return error;
    }

    if (connection->state != PARSE_BODY || size == 0)
        return HTTPS_OK;
    if (size > response->length - response->received)
        size = response->length - response->received;
    if (connection->sink == NULL || !connection->sink(connection->arg, data, size))
        return HTTPS_SINK_FAILED;
    response->received += size;
    if (response->received == response->length)
        connection->state = PARSE_DONE;
    return HTTPS_OK;
}

static HttpsError   GetTlsError(Connection *connection)
{
    int error = br_ssl_engine_last_error(&connection->work->client.eng);

    connection->response->tlsError = error;
    if (error >= BR_ERR_X509_OK && error <= BR_ERR_X509_NOT_TRUSTED)
        return HTTPS_BAD_CERTIFICATE;
    return error == BR_ERR_OK ? HTTPS_DISCONNECTED : HTTPS_TLS_FAILED;
}

static HttpsError   Transfer(Connection *connection)
{
    br_ssl_engine_context  *engine = &connection->work->client.eng;
    u64                     lastProgress = GetTimeMs();

    while (connection->state != PARSE_DONE)
    {
        u32             state = br_ssl_engine_current_state(engine);
        struct pollfd   pfd = { .fd = connection->fd, .events = 0 };
        size_t          size;
        ssize_t         moved = 0;
        u8             *buffer;

        if (IsCanceled(connection))
            return HTTPS_CANCELED;
        if ((state & BR_SSL_CLOSED) != 0)
            return GetTlsError(connection);

        if ((state & BR_SSL_RECVAPP) != 0)
        {
            HttpsError error;

            buffer = br_ssl_engine_recvapp_buf(engine, &size);
            error = ParseData(connection, buffer, size);
            if (error != HTTPS_OK)
                return error;
            br_ssl_engine_recvapp_ack(engine, size);
            lastProgress = GetTimeMs();
            continue;
        }
        if ((state & BR_SSL_SENDAPP) != 0 && connection->requestSent < connection->requestSize)
        {
            u32 left = connection->requestSize - connection->requestSent;

            buffer = br_ssl_engine_sendapp_buf(engine, &size);
            if (size > left)
                size = left;
            memcpy(buffer, connection->work->request + connection->requestSent, size);
            br_ssl_engine_sendapp_ack(engine, size);
            connection->requestSent += size;
            if (connection->requestSent == connection->requestSize)
                br_ssl_engine_flush(engine, 0);
            continue;
        }

        if ((state & BR_SSL_SENDREC) != 0)
            pfd.events |= POLLOUT;
        if ((state & BR_SSL_RECVREC) != 0)
            pfd.events |= POLLIN;
        if (socPoll(&pfd, 1, 0) < 0 || (pfd.revents & (POLLERR | POLLNVAL)) != 0)
            return HTTPS_DISCONNECTED;

        if ((pfd.revents & POLLOUT) != 0)
        {
            buffer = br_ssl_engine_sendrec_buf(engine, &size);
            moved = socSend(connection->fd, buffer, size < SOCKET_CHUNK_SIZE ? size : SOCKET_CHUNK_SIZE, 0);
            if (moved > 0)
                br_ssl_engine_sendrec_ack(engine, moved);
        }
        else if ((pfd.revents & POLLIN) != 0)
        {
            buffer = br_ssl_engine_recvrec_buf(engine, &size);
            moved = socRecv(connection->fd, buffer, size < SOCKET_CHUNK_SIZE ? size : SOCKET_CHUNK_SIZE, 0);
            if (moved <= 0)
                return HTTPS_DISCONNECTED;
            br_ssl_engine_recvrec_ack(engine, moved);
        }
        else if ((pfd.revents & POLLHUP) != 0)
            return HTTPS_DISCONNECTED;

        if (moved > 0)
            lastProgress = GetTimeMs();
        else
        {
            if (GetTimeMs() - lastProgress > IDLE_TIMEOUT_MS)
                return HTTPS_TIMEOUT;
            svcSleepThread(WAIT_STEP_MS * 1000 * 1000LL);
        }
    }
    return HTTPS_OK;
}

HttpsError  Https_Get(HttpsWork *work, const char *url, HttpsResponse *response, HttpsSink sink, void *arg, const volatile bool *cancel)
{
    Connection  connection =
    {
        .work = work,
        .response = response,
        .sink = sink,
        .arg = arg,
        .cancel = cancel,
        .fd = -1,
    };
    HttpsError  error;

    memset(response, 0, sizeof(*response));
    error = ParseUrl(work, url, &connection.requestSize);
    if (error == HTTPS_OK)
        error = Connect(&connection);
    if (error == HTTPS_OK && !SetUpTls(work))
        error = HTTPS_NO_RANDOM;
    if (error == HTTPS_OK)
        error = Transfer(&connection);
    if (connection.fd >= 0)
        socClose(connection.fd);
    return error;
}
