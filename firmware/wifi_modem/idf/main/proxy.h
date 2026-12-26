#pragma once
#include "net.h"
#include "lwip/netif.h"
/* Web requests from the Mac to any port 80 are steered to our own web server; proxyOrigin() tells where they were meant to go.
 * Connections to any port 443 are steered the same way, to the TLS carrier (tls.cpp). */
void note(const char *fmt, ...);                         /* small event log, shown to the Mac at http://10.0.5.1/log */
void noteDump(Conn &c);
void proxyStart(struct netif *mac);                     /* call in the tcpip thread after pppos_create */
uint32_t proxyOrigin(uint16_t macPort);                 /* 0 = meant for us */
void proxyName(uint32_t ip, const char *name);          /* from the DNS relay, for requests without a Host line */
void proxyNameOf(uint32_t ip, char *name, size_t room); /* the name the Mac asked for that gave this address ("" = none) */
void proxyServe(Conn &c, uint32_t ip, const Str &req, const Str &headers, int bodyLen);
void traceStart();                                      /* console: record the next 400 TCP packets to and from the Mac */
void traceDump();
extern volatile uint32_t macWindow, wndClamped;         /* most bytes ever on their way to the Mac (0 = as much as it offers); packets changed */
