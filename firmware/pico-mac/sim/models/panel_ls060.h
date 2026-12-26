/*
 * Virtual board: Sharp LS060S2UD01 panel model (panel_ls060.c).
 * panel_ls060_init() / panel_ls060_finish() are declared in sim.h.
 */
#ifndef PANEL_LS060_H
#define PANEL_LS060_H

#ifdef __cplusplus
extern "C" {
#endif

/* Save the image the panel currently shows, turned back by the DISPDIR in force so the host frame is upright,
 * to <sim_out_dir()>/frames/<name>.png, and sim_note("panel", "snapshot_<name>", size, DISPDIR, black-pixel
 * fraction, FNV-1a 32-bit hash of the 8-bit grey image, frames displayed, sim time). Takes sim_lock() itself;
 * callable from any thread. */
void panel_ls060_snapshot(const char *name);

#ifdef __cplusplus
}
#endif
#endif
