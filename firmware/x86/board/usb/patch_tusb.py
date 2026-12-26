"""patch_tusb.py <tinyusb folder> <out folder>: copies of three TinyUSB 0.18 files with the places changed where a device, or the hub, that disappears
stops the whole firmware. The Pico SDK itself is not touched. Every text must be there exactly once, or nothing is written.

Why: the original calls panic() in its driver (the Mac firmware died of "Invalid speed") and has no time limit for
a control request: pulled out in the middle of one, a device leaves the host waiting for ever, and nothing plugged in later is seen."""
import os, sys
T, OUT = sys.argv[1], sys.argv[2]
P = 'portable/raspberrypi/rp2040/'
FAULT = 'usb_faults[%s]++;'
EDITS = {
P + 'hcd_rp2040.c': [
 # the endpoint for control requests: when it was started, and how to stop it
 ('#define epx (ep_pool[0])\n', '''#define epx (ep_pool[0])
volatile uint32_t usb_faults[USB_F_N];
static volatile uint32_t epx_since;
static void epx_stop(void);
'''),
 # the hub left the bus: any speed will do, the removal is on its way
 ('''      panic("Invalid speed\\n");
''', '''      usb_faults[USB_F_SPEED]++;
      return TUSB_SPEED_FULL;
'''),
 ('''  // EP may have been stalled?
  assert(ep->active);
''', '''  if ( !ep->active ) { usb_faults[USB_F_INACTIVE]++; return; }	// closed while the last packet came in
'''),
 ('''    struct hw_endpoint *ep = &epx;
    assert(ep->active);
    // Set transferred''', '''    struct hw_endpoint *ep = &epx;
    if ( !ep->active ) { usb_faults[USB_F_INACTIVE]++; return; }
    // Set transferred'''),
 ('    panic("Unhandled buffer %d\\n", remaining_buffers);\n', '    usb_faults[USB_F_BUFFER]++;\n    usb_hw_clear->buf_status = remaining_buffers;\n'),
 # a stall belongs to the control endpoint only if that one is at work
 ('    hw_xfer_complete(&epx, XFER_RESULT_STALLED);\n', '    if ( epx.active ) hw_xfer_complete(&epx, XFER_RESULT_STALLED); else usb_faults[USB_F_INACTIVE]++;\n'),
 ('''    panic("Data Seq Error \\n");
''', '''    handled |= USB_INTS_ERROR_DATA_SEQ_BITS;
    usb_faults[USB_F_SEQ]++;
'''),
 # the original switches this interrupt on and then has no code for it
 ('''  if ( status ^ handled )
  {
    panic("Unhandled IRQ 0x%x\\n", (uint) (status ^ handled));
  }
''', '''  if ( status & USB_INTS_HOST_RESUME_BITS )
  {
    handled |= USB_INTS_HOST_RESUME_BITS;
    usb_hw_clear->sie_status = USB_SIE_STATUS_RESUME_BITS;
  }

  if ( status ^ handled )
  {
    usb_faults[USB_F_IRQ]++;
    usb_hw_clear->inte = status ^ handled;
  }
'''),
 ('''  (void) rhport;

  if (dev_addr == 0) return;
''', '''  (void) rhport;

  if (epx.configured && epx.active && epx.dev_addr == dev_addr) epx_stop();
  if (dev_addr == 0) return;
'''),
 ('''  if ( ep == &epx )
  {
    hw_endpoint_xfer_start(ep, buffer, buflen);
''', '''  if ( ep == &epx )
  {
    epx_since = time_us_32();
    hw_endpoint_xfer_start(ep, buffer, buflen);
'''),
 ('''  (void) rhport;
  (void) dev_addr;
  (void) ep_addr;
  // TODO not implemented yet
  return false;
}
''', '''  (void) rhport;
  if ( tu_edpt_number(ep_addr) || !epx.configured || !epx.active || epx.dev_addr != dev_addr ) return false;
  epx_stop();
  return true;
}

static void epx_stop(void)
{
  uint32_t save = save_and_disable_interrupts();
  usb_hw->sie_ctrl = SIE_CTRL_BASE | USB_SIE_CTRL_STOP_TRANS_BITS;
  busy_wait_us_32(100);		// longer than a packet
  usb_hw->sie_ctrl = SIE_CTRL_BASE;
  *epx.buffer_control = 0;
  usb_hw_clear->buf_status = 3;
  usb_hw_clear->sie_status = USB_SIE_STATUS_TRANS_COMPLETE_BITS | USB_SIE_STATUS_STALL_REC_BITS | USB_SIE_STATUS_RX_TIMEOUT_BITS | USB_SIE_STATUS_DATA_SEQ_ERROR_BITS;
  hw_endpoint_reset_transfer(&epx);
  restore_interrupts(save);
}

// a control request that got no answer for so long is given up and reported as failed; true if there was one
bool usb_hcd_watch(uint32_t limit_us)
{
  if ( !epx.active || time_us_32() - epx_since < limit_us ) return false;
  uint32_t save = save_and_disable_interrupts();
  bool still = epx.active;
  uint8_t dev = epx.dev_addr, ea = epx.ep_addr;
  if ( still ) epx_stop();
  restore_interrupts(save);
  if ( still ) hcd_event_xfer_complete(dev, ea, 0, XFER_RESULT_FAILED, false);
  return still;
}
'''),
 ('''  ep->remaining_len = 8;
  ep->active = true;
''', '''  ep->remaining_len = 8;
  epx_since = time_us_32();
  ep->active = true;
'''),
 # the original polls bulk endpoints as interrupt endpoints; there the field is no interval, and some sticks have FFh in it
 ('                    ep_desc->bInterval);\n', '                    ep_desc->bmAttributes.xfer == TUSB_XFER_BULK ? 0 : ep_desc->bInterval);\n'),
 ('  panic("hcd_clear_stall");\n  // return true;\n', '  return false;\n'),
],
P + 'rp2040_usb.c': [
 ('        panic("ep %02X was already available", ep->ep_addr);\n', '        usb_faults[USB_F_AVAILABLE]++;\n'),
 ('    panic("Can\'t continue xfer on inactive ep %02X", ep->ep_addr);\n', '    usb_faults[USB_F_INACTIVE]++;\n    hw_endpoint_lock_update(ep, -1);\n    return false;\n'),
],
'host/usbh.c': [
 # two devices waiting for a third one to be done: the original goes round and round here and never comes back (seen with test/simtest.py cut)
 ('''            bool is_empty = osal_queue_empty(_usbh_q);
            queue_event(&event, in_isr);

            if (is_empty) {
              // Exit if this is the only event in the queue, otherwise we may loop forever
              return;
            }
''', '''            osal_queue_send(_usbh_q, &event, in_isr);	// not queue_event(): it is no news
            return;
'''),
 # a device that did not answer keeps listening to address 0, where the next one is spoken to: switch its port off, as other hosts do
 ('''    if (!retry) {
      enum_full_complete();
    }
''', '''    if (!retry) {
      enum_failed();
    }
'''),
 ('''// process device enumeration
static void process_enumeration(''', '''static void enum_failed_done(tuh_xfer_t* xfer) {
  (void) xfer;
  enum_full_complete();
}
static void enum_failed(void) {
  bool known = false;	// it got an address of its own: leave it
  for (uint8_t i = 0; i < TOTAL_DEVICES; i++) {
    usbh_device_t const* dev = &_usbh_devices[i];
    if (dev->addressed && dev->hub_addr == _dev0.hub_addr && dev->hub_port == _dev0.hub_port) known = true;
  }
  if (_dev0.enumerating && _dev0.hub_addr && !known &&
      hub_port_clear_feature(_dev0.hub_addr, _dev0.hub_port, HUB_FEATURE_PORT_ENABLE, enum_failed_done, 0)) return;
  enum_full_complete();
}

// process device enumeration
static void process_enumeration('''),
 # the hub left during the half second of waiting for the plug to sit: the original stops here and serves nobody any more
 ('''    TU_ASSERT(hub_port_get_status(_dev0.hub_addr, _dev0.hub_port, _usbh_epbuf.ctrl,
                                  process_enumeration, ENUM_HUB_CLEAR_RESET_1));
''', '''    if (!hub_port_get_status(_dev0.hub_addr, _dev0.hub_port, _usbh_epbuf.ctrl,
                             process_enumeration, ENUM_HUB_CLEAR_RESET_1)) { enum_full_complete(); return false; }
'''),
 # the hub gone means the device on its port, being looked at, is gone too, and so is the request to it
 ('''      if ((event->rhport == _dev0.rhport) && (event->connection.hub_addr == _dev0.hub_addr) &&
          (event->connection.hub_port == _dev0.hub_port)) {
''', '''      if (event->connection.hub_addr == 0 || ((event->rhport == _dev0.rhport) && (event->connection.hub_addr == _dev0.hub_addr) &&
          (event->connection.hub_port == _dev0.hub_port))) {
'''),
 ('''        process_removing_device(event.rhport, event.connection.hub_addr, event.connection.hub_port);

        #if CFG_TUH_HUB
''', '''        if (!_dev0.enumerating && _ctrl_xfer.daddr == 0 && _ctrl_xfer.stage != CONTROL_STAGE_IDLE) tuh_edpt_abort_xfer(0, 0);
        process_removing_device(event.rhport, event.connection.hub_addr, event.connection.hub_port);

        #if CFG_TUH_HUB
'''),
 # pulled out and something plugged in before anybody looked: the hub says only "changed, there". The old device is gone all the same
 ('''          _dev0.enumerating = 1;
''', '''          process_removing_device(event.rhport, event.connection.hub_addr, event.connection.hub_port);
          _dev0.enumerating = 1;
'''),
 ('''  if (_dev0.hub_addr) hub_edpt_status_xfer(_dev0.hub_addr);
#endif

}
''', '''  if (_dev0.hub_addr) hub_edpt_status_xfer(_dev0.hub_addr);
#endif

}

// for usb_host.c: is a device being looked at, at which stage is the control request; and stop looking at it (many of the
// checks above return without saying that the enumeration is over, and no other device gets its turn)
uint32_t usbh_vnb_state(void) {
  return _dev0.enumerating | (uint32_t) _ctrl_xfer.stage << 8 | (uint32_t) _dev0.hub_port << 16;
}
void usbh_vnb_give_up(void) {
  if (_ctrl_xfer.stage != CONTROL_STAGE_IDLE) tuh_edpt_abort_xfer(_ctrl_xfer.daddr, 0);
  enum_failed();
}
'''),
],
}
new = {}
for f, l in EDITS.items():
    t = open('%s/src/%s' % (T, f), newline='').read().replace('\r\n', '\n')
    for a, b in l:
        if t.count(a) != 1: sys.exit('patch_tusb.py: %s: found %d times, not once:\n%s' % (f, t.count(a), a))
        t = t.replace(a, b)
    if 'panic(' in t: sys.exit('patch_tusb.py: %s still has a panic()' % f)
    new[f] = t
os.makedirs(OUT, exist_ok=True)
for f, t in new.items():
    p = '%s/%s' % (OUT, os.path.basename(f))
    if not os.path.exists(p) or open(p).read() != t: open(p, 'w', newline='\n').write(t)
