#pragma once
/* TLS for the Mac: the Mac cannot do TLS, so a connection it opens to port 443 of any host is carried
 * to that host inside TLS. The modem is a transport only: it adds and removes the encryption and passes every byte through
 * unread. What is said inside (HTTP, an API, a chat) is the Mac program's business. See tls.cpp. */
void tlsStart();                                /* the listener task */
void tlsProbe(const char *line);                /* console test "<host> [<path> [0|1]]": TLS to host:443, one GET, prints the first line back */
