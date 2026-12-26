/* Board wiring loaded from out/wiring.txt (written by tools/gen_wiring.py from the KiCad netlists). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim.h"
#include "sim_internal.h"

#define MAX_WIRES 512

struct wire { char dev[24]; char fn[24]; int value; char net[64]; };
static struct wire wires[MAX_WIRES];
static unsigned nwires;
static int pull_dir[SIM_NUM_GPIO], pull_ohms[SIM_NUM_GPIO];
static int usb_sel_gpio = -1;
static char gpio_net[SIM_NUM_GPIO][64];

/* GPIO whose net has this name (last path component, e.g. "LID_N"), or -1. */
int sim_wiring_gpio_by_net(const char *net)
{
        for (int g = 0; g < SIM_NUM_GPIO; g++)
                if (!strcmp(gpio_net[g], net))
                        return g;
        return -1;
}
static int usb_to_hub[2];

static int parse_value(const char *v)
{
        if (!strcmp(v, "LOW") || !strcmp(v, "PULL_LOW"))
                return SIM_WIRE_LOW;
        if (!strcmp(v, "HIGH") || !strcmp(v, "PULL_HIGH"))
                return SIM_WIRE_HIGH;
        if (!strcmp(v, "OTHER"))
                return SIM_WIRE_OTHER;
        if (!strcmp(v, "NC"))
                return SIM_WIRE_NC;
        char *end;
        long g = strtol(v, &end, 10);
        if (*end == 0 && g >= 0 && g < SIM_NUM_GPIO)
                return (int)g;
        return SIM_WIRE_NC;
}

bool sim_wiring_load(const char *path)
{
        FILE *f = fopen(path, "r");
        if (!f) {
                sim_fail("wiring", "cannot open %s (run tools/gen_wiring.py)", path);
                return false;
        }
        char line[512];
        unsigned nchecks = 0, nfail = 0;
        while (fgets(line, sizeof(line), f)) {
                char a[32], b[32], c[32], d[64], e[512];
                int nf;
                line[strcspn(line, "\r\n")] = 0;
                if (line[0] == '#' || !line[0])
                        continue;
                d[0] = 0;
                if (!strncmp(line, "wire ", 5) && (nf = sscanf(line, "wire %31s %31s %31s %63s", a, b, c, d)) >= 3 &&
                    nwires < MAX_WIRES) {
                        struct wire *w = &wires[nwires++];
                        snprintf(w->dev, sizeof(w->dev), "%s", a);
                        snprintf(w->fn, sizeof(w->fn), "%s", b);
                        w->value = parse_value(c);
                        snprintf(w->net, sizeof(w->net), "%s", nf >= 4 ? d : "");
                } else if (sscanf(line, "pull %31s %31s %31s", a, b, c) == 3) {
                        int g = atoi(a);
                        if (g >= 0 && g < SIM_NUM_GPIO) {
                                pull_dir[g] = !strcmp(b, "up") ? 1 : -1;
                                pull_ohms[g] = atoi(c);
                        }
                } else if (sscanf(line, "usbpath %31s %31s hub_upstream %31s", a, b, c) == 3) {
                        usb_sel_gpio = atoi(a);
                        usb_to_hub[atoi(b) & 1] = !strcmp(c, "yes");
                } else if (sscanf(line, "check %31s %31s %511[^\n]", a, b, e) >= 2) {
                        nchecks++;
                        if (strcmp(a, "ok")) {
                                nfail++;
                                sim_fail("wiring", "%s: %s", b, e);
                        }
                } else if (sscanf(line, "gpionet %31s %63s", a, d) == 2) {
                        int g = atoi(a);
                        if (g >= 0 && g < SIM_NUM_GPIO)
                                snprintf(gpio_net[g], sizeof(gpio_net[g]), "%s", d);
                } else if (sscanf(line, "usbmux %31s", a) == 1) {
                        /* informational */
                } else {
                        sim_log("wiring", "ignored line: %s", line);
                }
        }
        fclose(f);
        sim_note("wiring", "device_pins", "%u", nwires);
        sim_note("wiring", "static_checks", "%u (%u failed)", nchecks, nfail);
        sim_log("wiring", "loaded %u device pins, %u static checks (%u failed) from %s", nwires, nchecks, nfail, path);
        return true;
}

static const struct wire *find(const char *dev, const char *fn)
{
        for (unsigned i = 0; i < nwires; i++)
                if (!strcmp(wires[i].dev, dev) && !strcmp(wires[i].fn, fn))
                        return &wires[i];
        return NULL;
}

int sim_wire(const char *dev, const char *fn)
{
        const struct wire *w = find(dev, fn);
        if (!w) {
                sim_log("wiring", "no wiring entry for %s.%s", dev, fn);
                return SIM_WIRE_NC;
        }
        return w->value;
}

const char *sim_wire_net(const char *dev, const char *fn)
{
        const struct wire *w = find(dev, fn);
        return w ? w->net : "";
}

int sim_wiring_pull(int gpio, int *ohms)
{
        if (gpio < 0 || gpio >= SIM_NUM_GPIO)
                return 0;
        if (ohms)
                *ohms = pull_ohms[gpio];
        return pull_dir[gpio];
}

int sim_wiring_usbpath_gpio(void) { return usb_sel_gpio; }
bool sim_wiring_usbpath_to_hub(int level) { return usb_to_hub[level & 1] != 0; }
