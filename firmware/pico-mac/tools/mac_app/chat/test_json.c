/* test_json.c : the text half of Chat (chatjson.h) on any computer.  cc -o test_json test_json.c && ./test_json */
#include <stdio.h>
#include <string.h>
#define NULL ((void *)0)
#include "chatjson.h"

static int bad;
static void check(const char *what, const char *http, int wantOk, const char *want)
{
    static char r[8192], out[4096];
    int ok;
    long n = strlen(http), len;
    memcpy(r, http, n);
    len = extractAnswer(r, n, out, sizeof out, &ok);
    out[len] = 0;
    if (ok != wantOk || strcmp(out, want)) { bad++; printf("FAIL %s: ok %d, got [%s]\n", what, ok, out); }
    else printf("ok   %s\n", what);
}

static void checkKey(const char *what, const char *text, long n, const char *want)
{
    char out[256];
    long k = keyFromText(text, n < 0 ? (long)strlen(text) : n, out, sizeof out);
    if (k != (long)strlen(want) || strcmp(out, want)) { bad++; printf("FAIL key file, %s: got [%s]\n", what, out); }
    else printf("ok   key file, %s\n", what);
}

static void checkModels(const char *what, const char *answer, long wantCount, const char *want)
{
    static char r[12000], list[6000], err[700], flat[6200];
    long used = 0, n = strlen(answer), count, i, p = 0;
    memcpy(r, answer, n);
    count = modelNames(r, n, list, &used, sizeof list, err, sizeof err);
    flat[0] = 0;
    if (count < 0) strcpy(flat, err);
    else for (i = 0; i < count; i++) { strcat(flat, list + p); strcat(flat, "|"); p += strlen(list + p) + 1; }
    if (count != wantCount || (want && strcmp(flat, want)) || (count >= 0 && p != used) || used > (long)sizeof list) {
        bad++;
        printf("FAIL %s: %ld [%s]\n", what, count, flat);
    } else printf("ok   %s\n", what);
}

int main(void)
{
    checkKey("plain", "sk-test_PLACEHOLDER-0123456789", -1, "sk-test_PLACEHOLDER-0123456789");
    checkKey("line end from Windows, spaces", "  sk-test_PLACEHOLDER-01  \r\n", -1, "sk-test_PLACEHOLDER-01");
    checkKey("byte-order mark", "\xEF\xBB\xBFsk-test_PLACEHOLDER-02\n", -1, "sk-test_PLACEHOLDER-02");
    checkKey("16-bit text", "\xFF\xFEs\0k\0-\0a\0b\0\r\0\n\0", 16, "sk-ab");
    checkKey("name in front", "OPENAI_API_KEY=sk-test_PLACEHOLDER-03\n", -1, "sk-test_PLACEHOLDER-03");
    checkKey("name, spaces and quotes", "OPENAI_API_KEY = \"sk-test_PLACEHOLDER-04\"\n", -1, "sk-test_PLACEHOLDER-04");
    checkKey("comment and empty lines first", "# my key\n\n\nsk-test_PLACEHOLDER-05\nsecond line\n", -1, "sk-test_PLACEHOLDER-05");
    checkKey("padding at the end is part of the key", "abcDEF012==\n", -1, "abcDEF012==");
    checkKey("empty file", "", -1, "");
    checkKey("only a comment", "# nothing here\n", -1, "");
    checkKey("word after the key is dropped", "sk-test_PLACEHOLDER-06 (work)\n", -1, "sk-test_PLACEHOLDER-06");

    char j[200], *e;
    check("responses form",
          "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n"
          "{\"id\":\"resp_1\",\"object\":\"response\",\"status\":\"completed\",\"error\":null,\"instructions\":\"You are answering on a 1991 Macintosh\","
          "\"model\":\"m\",\"output\":[{\"id\":\"rs_1\",\"type\":\"reasoning\",\"summary\":[]},{\"id\":\"msg_1\",\"type\":\"message\",\"status\":\"completed\","
          "\"content\":[{\"type\":\"output_text\",\"annotations\":[],\"logprobs\":[],\"text\":\"Line one.\\nSay \\\"hi\\\" \\u2014 caf\\u00e9 \xe2\x80\x9cq\xe2\x80\x9d\\n\"}],"
          "\"role\":\"assistant\"}],\"text\":{\"format\":{\"type\":\"text\"}},\"usage\":{\"total_tokens\":9}}",
          1, "Line one.\rSay \"hi\" \xd1 caf\x8e \xd2q\xd3");
    check("responses form, text before type",
          "HTTP/1.0 200 OK\r\n\r\n{\"output\":[{\"type\":\"message\",\"content\":[{\"text\":\"early\",\"type\":\"output_text\"}]}],\"output_text\":\"early\"}",
          1, "early");
    check("chat completions form",
          "HTTP/1.1 200 OK\r\nServer: x\r\n\r\n{\"id\":\"chatcmpl-1\",\"choices\":[{\"index\":0,\"message\":{\"role\":\"assistant\",\"content\":\"Hello!\",\"refusal\":null},"
          "\"finish_reason\":\"stop\"}],\"usage\":{}}",
          1, "Hello!");
    check("chunked",
          "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n19\r\n{\"choices\":[{\"message\":{\"\r\n1b\r\ncontent\":\"in two parts\"}}]}\r\n0\r\n\r\n",
          1, "in two parts");
    check("error",
          "HTTP/1.1 401 Unauthorized\r\n\r\n{\n  \"error\": {\n    \"message\": \"Incorrect API key provided.\",\n    \"type\": \"invalid_request_error\"\n  }\n}",
          0, "the host said 401: Incorrect API key provided.");
    check("no text", "HTTP/1.1 200 OK\r\n\r\n{\"status\":\"incomplete\",\"output\":[{\"type\":\"reasoning\",\"summary\":[]}]}", 0, "the answer had no text in it");
    check("nothing", "", 0, "the connection was closed without an answer (the modem's log at http://10.0.5.1/log says why)");
    check("not HTTP", "garbage without end", 0, "the answer was cut short");
    e = jsonText(j, j + sizeof j, "a \"q\"\rb\\ \x8e \xd2x\xd3\t.", 16);
    *e = 0;
    if (strcmp(j, "a \\\"q\\\"\\nb\\\\ \\u00e9 \"x\" .")) { bad++; printf("FAIL jsonText: [%s]\n", j); } else printf("ok   jsonText\n");
    checkModels("list as the host prints it",
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n{\n  \"object\": \"list\",\n  \"data\": [\n    {\n      \"id\": \"gpt-6.2-sol\",\n"
                "      \"object\": \"model\",\n      \"created\": 1686935002,\n      \"owned_by\": \"openai\"\n    },\n    {\n      \"id\": \"text-embedding-9\",\n"
                "      \"object\": \"model\"\n    },\n    {\n      \"id\": \"gpt-6.1-terra\",\n      \"object\": \"model\"\n    },\n"
                "    {\"id\":\"gpt-6.2-sol\",\"object\":\"model\"},{\"id\":\"whisper-3\"},{\"id\":\"a-model\"}\n  ],\n  \"first_id\": \"x\",\n  \"object\": \"list\"\n}",
                3, "a-model|gpt-6.1-terra|gpt-6.2-sol|");
    checkModels("the host's answer of 2026-12-22 for a key limited to two models",
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 420\r\nalt-svc: h3=\":443\"; ma=86400\r\n\r\n{\n  \"object\": \"list\",\n  \"data\": [\n    {\n"
                "      \"id\": \"gpt-6.2-sol\",\n      \"object\": \"model\",\n      \"created\": 1793642820,\n      \"owned_by\": \"system\",\n      \"shutdown_date\": null\n    },\n"
                "    {\n      \"id\": \"gpt-6.1-terra\",\n      \"object\": \"model\",\n      \"created\": 1791908780,\n      \"owned_by\": \"system\",\n      \"shutdown_date\": null\n    }\n"
                "  ],\n  \"first_id\": \"gpt-6.2-sol\",\n  \"has_more\": false,\n  \"last_id\": \"gpt-6.1-terra\"\n}",
                2, "gpt-6.1-terra|gpt-6.2-sol|");
    checkModels("not allowed",
                "HTTP/1.1 403 Forbidden\r\n\r\n{\"error\":{\"message\":\"You have insufficient permissions for this operation.\",\"type\":\"invalid_request_error\"}}",
                -1, "the host said 403: You have insufficient permissions for this operation.");
    checkModels("empty list", "HTTP/1.1 200 OK\r\n\r\n{\"object\":\"list\",\"data\":[]}", -1, "the host's list had no model names in it");
    checkModels("nothing", "", -1, "the connection was closed without an answer (the modem's log at http://10.0.5.1/log says why)");
    checkModels("name too long", "HTTP/1.1 200 OK\r\n\r\n{\"data\":[{\"id\":\"ok\"},{\"id\":\"x123456789012345678901234567890123456789012345678901234567890\"}]}", 1, "ok|");
    {
        char many[12000], *m = many;
        int k;
        m += sprintf(m, "HTTP/1.1 200 OK\r\n\r\n{\"data\":[");
        for (k = 0; k < 150; k++) m += sprintf(m, "{\"id\":\"model-%03d-with-a-rather-long-name-to-fill-the-room\"},", 149 - k);
        sprintf(m, "{\"id\":\"z\"}]}");
        checkModels("more names than are kept", many, 100, NULL);
    }
    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad != 0;
}
