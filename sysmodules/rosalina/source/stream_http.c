#include <3ds.h>
#include <string.h>
#include <strings.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include "fmt.h"
#include "memory.h"
#include "minisoc.h"
#include "screen_stream.h"

#define MAX_CLIENTS         8
#define REQUEST_LINE_SIZE   64
#define REQUEST_MAX_SIZE    8192
#define SEND_CHUNK_SIZE     0x8000
#define CLIENT_TIMEOUT      (3 * SYSCLOCK_ARM11)
#define CHECK_INTERVAL      (1 * SYSCLOCK_ARM11)
#define STATUS_SIZE         256

typedef enum
{
    CLIENT_FREE = 0,
    CLIENT_REQUEST,
    CLIENT_REPLY,
    CLIENT_STREAM,
    CLIENT_CLOSING,
}   ClientState;

typedef struct
{
    int         fd;
    u32         state;
    u32         screen;
    const u8   *data;
    u32         size;
    u64         lastProgress;
    const char *body;
    u32         bodySize;
    u32         requestSize;
    u32         lineSize;
    bool        hasRequest;
    bool        hasHost;
    bool        isHostAddress;
    char        request[REQUEST_LINE_SIZE];
    char        line[REQUEST_LINE_SIZE];
}   Client;

static const char g_page[] =
    "<!doctype html><html lang=ja><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1,minimum-scale=1'><title>3DS</title>"
    "<style>"
    "html,body{margin:0;height:100%;background:#000;overflow:hidden}"
    "#w{position:fixed;left:0;top:0;right:0;bottom:0;overflow:hidden}"
    "#a{position:absolute;left:50%;top:50%}"
    ".s{position:absolute;height:240px;overflow:hidden}"
    ".s img{position:absolute;left:50%;top:50%;width:240px;transform:translate(-50%,-50%) rotate(-90deg)}"
    "#t{left:0;top:0;width:400px}#t img{height:400px}"
    "#b{width:320px}#b img{height:320px}"
    "#i{position:fixed;left:8px;top:8px;padding:4px 8px;background:#000c;color:#fff;font:14px monospace}"
    "[hidden]{display:none}"
    "</style>"
    "<div id=w><div id=a><div class=s id=t><img alt=''></div><div class=s id=b><img alt=''></div></div></div>"
    "<div id=i>Connecting to the 3DS...</div>"
    "<script>"
    "const $=n=>document.getElementById(n),V=['both','top','bottom'],P={t:'/top',b:'/bottom'};"
    "let v=Math.max(0,V.indexOf(location.hash.slice(1))),id='',lost=0,shown=0,last;"
    "function info(){$('i').hidden=shown!=1}"
    "onerror=e=>{shown=1;info();$('i').textContent=e};"
    "for(const n in P)$(n).firstChild.onload=()=>{if(!shown){shown=2;info()}};"
    "function on(n){return !v||V[v]==(n=='t'?'top':'bottom')}"
    "function load(){for(const n in P){const m=$(n).firstChild;"
    "if(on(n))m.src=P[n]+'?'+Date.now();else m.removeAttribute('src')}}"
    "function fit(){const w=v==2?320:400,h=v?240:480;"
    "$('t').hidden=!on('t');$('b').hidden=!on('b');"
    "$('b').style.left=v?0:'40px';$('b').style.top=v?0:'240px';"
    "$('a').style.width=w+'px';$('a').style.height=h+'px';"
    "$('a').style.transform='translate(-50%,-50%) scale('+Math.min($('w').clientWidth/w,$('w').clientHeight/h)+')'}"
    "function show(n){v=n;history.replaceState(0,'','#'+V[v]);fit();load()}"
    "async function check(){try{"
    "const c=new AbortController,k=setTimeout(()=>c.abort(),4000),"
    "s=(await(await fetch('/status',{signal:c.signal})).text()).split(' '),now=performance.now();"
    "clearTimeout(k);"
    "if(lost||id&&id!=s[0]){last=0;load()}"
    "id=s[0];lost=0;"
    "if(last){const d=(now-last[0])/1000,f=i=>((s[i]-last[1][i])/d);"
    "$('i').textContent='top '+f(1).toFixed(1)+' fps / bottom '+f(2).toFixed(1)+' fps / '+(f(3)/1024).toFixed(0)"
    "+' KB/s / encode '+(s[4]/1000).toFixed(1)+' ms'+(s[5]=='1'?' (direct)':'')}"
    "last=[now,s]}catch(e){lost=1;$('i').textContent='...'}"
    "setTimeout(check,2000)}"
    "addEventListener('resize',fit);"
    "addEventListener('hashchange',()=>show(Math.max(0,V.indexOf(location.hash.slice(1)))));"
    "addEventListener('click',()=>show((v+1)%3));"
    "addEventListener('keydown',e=>{if(e.key=='i'){shown=shown==1?2:1;info()}"
    "if(e.key=='f')document.fullscreenElement?document.exitFullscreen():document.documentElement.requestFullscreen()});"
    "fit();function start(){load();check()}"
    "if(document.readyState=='complete')start();else addEventListener('load',()=>setTimeout(start,50));"
    "</script></html>";

static const char g_streamHeader[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n"
    "\r\n"
    "--frame\r\n";

static const char g_notFound[] =
    "HTTP/1.1 404 Not Found\r\n"
    "Content-Type: text/plain\r\n"
    "Connection: close\r\n"
    "\r\n"
    "3DS: 404 Not Found";
static const char g_forbidden[] =
    "HTTP/1.1 403 Forbidden\r\n"
    "Content-Type: text/plain\r\n"
    "Connection: close\r\n"
    "\r\n"
    "3DS: 403 Forbidden. Open the address shown on the 3DS.";
static const char g_busy[] =
    "HTTP/1.1 503 Service Unavailable\r\n"
    "Content-Type: text/plain\r\n"
    "Connection: close\r\n"
    "\r\n"
    "3DS: 503 Busy. Reload the page.";

static Client   g_clients[MAX_CLIENTS];
static char     g_status[MAX_CLIENTS][STATUS_SIZE];
static u32      g_sentFrames[STREAM_SCREEN_COUNT];
static u32      g_sentBytes;
static u32      g_startId;
static vu32     g_isReady;

bool    StreamHttp_IsReady(void)
{
    return g_isReady;
}

static void     UpdateScreenMask(void)
{
    u32 mask = 0;

    for (u32 i = 0; i < MAX_CLIENTS; ++i)
        if (g_clients[i].state == CLIENT_STREAM)
            mask |= 1u << g_clients[i].screen;
    ScreenStream_SetScreenMask(mask);
}

static void     CloseClient(Client *client)
{
    bool isStream = client->state == CLIENT_STREAM;

    socClose(client->fd);
    client->state = CLIENT_FREE;
    client->size = 0;
    if (isStream)
        UpdateScreenMask();
}

static void     Reply(Client *client, const char *data, u32 size)
{
    client->state = CLIENT_REPLY;
    client->data = (const u8 *)data;
    client->size = size;
}

static bool     StartsWith(const char *text, const char *prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

static bool     IsPath(const char *request, const char *path)
{
    u32 length = strlen(path);

    return strncmp(request, path, length) == 0 && (request[length] == ' ' || request[length] == '?');
}

static bool     IsHostAddress(const char *host)
{
    for (; *host != 0; ++host)
        if (*host != ' ' && *host != '.' && *host != ':' && (*host < '0' || *host > '9'))
            return false;
    return true;
}

static void     ReplyPage(Client *client)
{
    char *header = g_status[client - g_clients];

    Reply(client, header, (u32)sprintf(header,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %lu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n", (u32)(sizeof(g_page) - 1)));
    client->body = g_page;
    client->bodySize = sizeof(g_page) - 1;
}

static void     HandleRequest(Client *client)
{
    const char *path = client->request + 4;

    if (!StartsWith(client->request, "GET "))
        Reply(client, g_notFound, sizeof(g_notFound) - 1);
    else if (!client->hasHost || !client->isHostAddress)
        Reply(client, g_forbidden, sizeof(g_forbidden) - 1);
    else if (IsPath(path, "/"))
        ReplyPage(client);
    else if (IsPath(path, "/status"))
    {
        char   *status = g_status[client - g_clients];
        u32     encodeTime, isDirect;

        ScreenStream_GetStats(&encodeTime, &isDirect);
        Reply(client, status, (u32)sprintf(status,
            "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n"
            "%lu %lu %lu %lu %lu %lu",
            g_startId, g_sentFrames[STREAM_SCREEN_TOP], g_sentFrames[STREAM_SCREEN_BOTTOM], g_sentBytes, encodeTime, isDirect));
    }
    else if (IsPath(path, "/top") || IsPath(path, "/bottom"))
    {
        client->screen = IsPath(path, "/top") ? STREAM_SCREEN_TOP : STREAM_SCREEN_BOTTOM;
        if (socSend(client->fd, g_streamHeader, sizeof(g_streamHeader) - 1, 0) != (ssize_t)(sizeof(g_streamHeader) - 1))
        {
            CloseClient(client);
            return;
        }
        client->state = CLIENT_STREAM;
        ScreenStream_RequestScreen(client->screen);
        UpdateScreenMask();
    }
    else
        Reply(client, g_notFound, sizeof(g_notFound) - 1);
}

static void     ReadLine(Client *client)
{
    if (!client->hasRequest)
    {
        strcpy(client->request, client->line);
        client->hasRequest = true;
    }
    else if (strncasecmp(client->line, "Host:", 5) == 0)
    {
        client->isHostAddress = IsHostAddress(client->line + 5) && (!client->hasHost || client->isHostAddress);
        client->hasHost = true;
    }
}

static void     ReceiveRequest(Client *client)
{
    char    data[256];
    ssize_t size = socRecv(client->fd, data, sizeof(data), 0);

    if (size <= 0)
    {
        CloseClient(client);
        return;
    }
    if (client->state != CLIENT_REQUEST)
        return;

    client->requestSize += (u32)size;
    for (ssize_t i = 0; i < size; ++i)
    {
        if (data[i] == '\r')
            continue;
        if (data[i] != '\n')
        {
            if (client->lineSize < REQUEST_LINE_SIZE - 1)
                client->line[client->lineSize++] = data[i];
            continue;
        }
        if (client->lineSize == 0)
        {
            HandleRequest(client);
            return;
        }
        client->line[client->lineSize] = 0;
        client->lineSize = 0;
        ReadLine(client);
    }
    if (client->requestSize > REQUEST_MAX_SIZE)
        CloseClient(client);
}

static void     SendData(Client *client)
{
    u32     chunk = client->size < SEND_CHUNK_SIZE ? client->size : SEND_CHUNK_SIZE;
    ssize_t sent = socSend(client->fd, client->data, chunk, 0);

    if (sent <= 0)
        return;

    client->data += sent;
    client->size -= (u32)sent;
    client->lastProgress = svcGetSystemTick();
    g_sentBytes += (u32)sent;
    if (client->size != 0)
        return;
    if (client->state == CLIENT_REPLY && client->bodySize != 0)
    {
        client->data = (const u8 *)client->body;
        client->size = client->bodySize;
        client->bodySize = 0;
    }
    else if (client->state == CLIENT_REPLY)
    {
        client->state = CLIENT_CLOSING;
        if (socShutdown(client->fd, SHUT_WR) != 0)
            CloseClient(client);
    }
    else
        ++g_sentFrames[client->screen];
}

static void     AcceptClient(int listener)
{
    int fd = socAccept(listener, NULL, NULL);
    int noDelay = 1;
    int bufferSize = 0x8000;

    if (fd < 0)
        return;

    socSetNonBlocking(fd);
    for (u32 i = 0; i < MAX_CLIENTS; ++i)
    {
        Client *client = &g_clients[i];

        if (client->state != CLIENT_FREE)
            continue;
        memset(client, 0, sizeof(*client));
        client->fd = fd;
        client->state = CLIENT_REQUEST;
        client->lastProgress = svcGetSystemTick();
        socSetsockopt(fd, SOL_TCP, TCP_NODELAY, &noDelay, sizeof(noDelay));
        socSetsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufferSize, sizeof(bufferSize));
        return;
    }
    socSend(fd, g_busy, sizeof(g_busy) - 1, 0);
    socClose(fd);
}

static int      OpenListener(u32 address)
{
    struct sockaddr_in  saddr = { 0 };
    int                 reuse = 1;
    int                 fd = socSocket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0)
        return -1;

    socSetsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    saddr.sin_family = AF_INET;
    saddr.sin_port = htons(SCREEN_STREAM_PORT);
    saddr.sin_addr.s_addr = address;
    if (socBind(fd, (struct sockaddr *)&saddr, sizeof(saddr)) != 0 || socListen(fd, MAX_CLIENTS) != 0)
    {
        socClose(fd);
        return -1;
    }
    return fd;
}

static bool     PollSockets(int listener, bool *isListenerBroken)
{
    struct pollfd   fds[MAX_CLIENTS + 1];
    Client         *clients[MAX_CLIENTS + 1];
    nfds_t          count = 1;
    int             res;

    fds[0].fd = listener;
    fds[0].events = POLLIN;
    for (u32 i = 0; i < MAX_CLIENTS; ++i)
    {
        if (g_clients[i].state == CLIENT_FREE)
            continue;
        clients[count] = &g_clients[i];
        fds[count].fd = g_clients[i].fd;
        fds[count].events = POLLIN | (g_clients[i].size != 0 ? POLLOUT : 0);
        ++count;
    }

    res = socPoll(fds, count, 0);
    if (res < 0)
        *isListenerBroken = true;
    if (res <= 0)
        return false;

    for (nfds_t i = 1; i < count; ++i)
    {
        if (fds[i].revents & (POLLHUP | POLLERR | POLLNVAL))
        {
            CloseClient(clients[i]);
            continue;
        }
        if (fds[i].revents & POLLIN)
            ReceiveRequest(clients[i]);
        if ((fds[i].revents & POLLOUT) && clients[i]->state != CLIENT_FREE && clients[i]->size != 0)
            SendData(clients[i]);
    }

    if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL))
        *isListenerBroken = true;
    else if (fds[0].revents & POLLIN)
        AcceptClient(listener);
    return true;
}

static void     CloseStuckClients(void)
{
    u64 now = svcGetSystemTick();

    for (u32 i = 0; i < MAX_CLIENTS; ++i)
    {
        Client *client = &g_clients[i];

        if (client->state != CLIENT_FREE && (client->size != 0 || client->state == CLIENT_REQUEST || client->state == CLIENT_CLOSING)
            && now - client->lastProgress > CLIENT_TIMEOUT)
            CloseClient(client);
    }
}

static bool     HasClients(void)
{
    for (u32 i = 0; i < MAX_CLIENTS; ++i)
        if (g_clients[i].state != CLIENT_FREE)
            return true;
    return false;
}

static bool     IsFrameInUse(void)
{
    for (u32 i = 0; i < MAX_CLIENTS; ++i)
        if (g_clients[i].state == CLIENT_STREAM && g_clients[i].size != 0)
            return true;
    return false;
}

static void     AssignFrame(const StreamFrame *frame)
{
    for (u32 i = 0; i < MAX_CLIENTS; ++i)
    {
        Client *client = &g_clients[i];

        if (client->state != CLIENT_STREAM || client->screen != frame->screen)
            continue;
        client->data = frame->data;
        client->size = frame->size;
        client->lastProgress = svcGetSystemTick();
    }
}

static void     Serve(int listener, u32 address)
{
    const StreamFrame  *frame = NULL;
    bool                isBroken = false;
    u64                 nextCheck = svcGetSystemTick() + CHECK_INTERVAL;

    while (!isBroken && !ScreenStream_ShouldStop())
    {
        bool isActive;

        if (frame == NULL)
        {
            frame = ScreenStream_WaitFrame((HasClients() ? 4 : 50) * 1000 * 1000LL);
            if (frame != NULL)
                AssignFrame(frame);
        }

        isActive = PollSockets(listener, &isBroken);
        CloseStuckClients();
        if (frame != NULL)
        {
            if (!IsFrameInUse())
            {
                ScreenStream_ReleaseFrame();
                frame = NULL;
            }
            else if (!isActive)
                svcSleepThread(1000 * 1000LL);
        }

        if (svcGetSystemTick() > nextCheck)
        {
            nextCheck = svcGetSystemTick() + CHECK_INTERVAL;
            if ((u32)socGethostid() != address)
                isBroken = true;
        }
    }

    for (u32 i = 0; i < MAX_CLIENTS; ++i)
        if (g_clients[i].state != CLIENT_FREE)
            CloseClient(&g_clients[i]);
    if (frame != NULL)
        ScreenStream_ReleaseFrame();
}

void    StreamHttp_Run(void)
{
    memset(g_clients, 0, sizeof(g_clients));
    memset(g_sentFrames, 0, sizeof(g_sentFrames));
    g_sentBytes = 0;
    g_startId = (u32)svcGetSystemTick();

    while (!ScreenStream_ShouldStop())
    {
        u32 address = (u32)socGethostid();
        int listener = -1;

        if (address != 0 && address != 0xFFFFFFFF && address != 0x0100007F)
            listener = OpenListener(address);
        if (listener < 0)
        {
            for (u32 i = 0; i < 10 && !ScreenStream_ShouldStop(); ++i)
                svcSleepThread(50 * 1000 * 1000LL);
            continue;
        }

        g_isReady = true;
        Serve(listener, address);
        g_isReady = false;
        socClose(listener);
    }
}
