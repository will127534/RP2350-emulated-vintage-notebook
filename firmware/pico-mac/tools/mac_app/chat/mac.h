/* The little of the Macintosh Toolbox that chat.c uses. Entry points: glue.S (made by gen_glue.py) and crt.S. */
typedef unsigned char Boolean;
typedef struct { short top, left, bottom, right; } Rect;
typedef struct { short v, h; } Point;
typedef struct { short what; long message; long when; Point where; short modifiers; } __attribute__((packed)) EventRecord;
typedef void *WindowPtr, *DialogPtr;
typedef char **Handle, **ControlHandle, **MenuHandle, **TEHandle;
#define PT(p) (*(long *)&(p))           /* a Point passed by value */
/* the fields of a TextEdit record used here */
#define TE_W(te, o) (*(short *)(*(te) + (o)))
#define TE_DEST_TOP 0
#define TE_VIEW_TOP 8
#define TE_VIEW_BOTTOM 12
#define TE_LINEHEIGHT 24
#define TE_SELSTART 32
#define TE_SELEND 34
#define TE_LENGTH 60
#define TE_TEXT(te) (*(Handle *)(*(te) + 62))
#define TE_NLINES 94

void InitGraf(void *), InitFonts(void), InitWindows(void), InitMenus(void), TEInit(void), InitDialogs(void *), InitCursor(void);
WindowPtr NewWindow(void *, const Rect *, const unsigned char *, long visible, long procID, void *behind, long goAway, long refCon);
void SetPort(void *);
ControlHandle NewControl(WindowPtr, const Rect *, const unsigned char *, long visible, long value, long min, long max, long procID, long refCon);
TEHandle TENew(const Rect *dest, const Rect *view);
void TESetText(const void *, long, TEHandle), TEInsert(const void *, long, TEHandle), TEKey(long, TEHandle), TEClick(long pt, long extend, TEHandle);
void TEIdle(TEHandle), TEActivate(TEHandle), TEDeactivate(TEHandle), TEUpdate(const Rect *, TEHandle), TEScroll(long dh, long dv, TEHandle);
void TESetSelect(long, long, TEHandle), TEDelete(TEHandle), TECut(TEHandle), TECopy(TEHandle), TEPaste(TEHandle);
long WaitNextEvent(long mask, EventRecord *, long sleep, void *rgn);
void SystemTask(void);
long FindWindow(long pt, WindowPtr *);
void SelectWindow(WindowPtr), DragWindow(WindowPtr, long pt, const Rect *), BeginUpdate(WindowPtr), EndUpdate(WindowPtr), SystemClick(EventRecord *, WindowPtr);
long TrackGoAway(WindowPtr, long pt);
void GlobalToLocal(Point *);
long FindControl(long pt, WindowPtr, ControlHandle *), TrackControl(ControlHandle, long pt, void *action), GetCtlValue(ControlHandle), GetCtlMax(ControlHandle);
void SetCtlValue(ControlHandle, long), SetCtlMax(ControlHandle, long), HiliteControl(ControlHandle, long), DrawControls(WindowPtr);
MenuHandle NewMenu(long id, const unsigned char *);
void AppendMenu(MenuHandle, const unsigned char *), AddResMenu(MenuHandle, long type), InsertMenu(MenuHandle, long before), DrawMenuBar(void), HiliteMenu(long);
long MenuSelect(long pt), MenuKey(long ch), OpenDeskAcc(const unsigned char *), SystemEdit(long);
void GetItem(MenuHandle, long item, unsigned char *), SetItem(MenuHandle, long item, const unsigned char *), CheckItem(MenuHandle, long item, long checked);
long CountMItems(MenuHandle);
void DelMenuItem(MenuHandle, long item);
DialogPtr GetNewDialog(long id, void *, void *behind);
void ModalDialog(void *filter, short *hit), GetDItem(DialogPtr, long item, short *type, Handle *h, Rect *box), GetIText(Handle, unsigned char *), SetIText(Handle, const unsigned char *);
void SelIText(DialogPtr, long item, long from, long to), DisposDialog(DialogPtr), ParamText(const unsigned char *, const unsigned char *, const unsigned char *, const unsigned char *);
long Alert(long id, void *filter);
void EraseRect(const Rect *), FrameRect(const Rect *), MoveTo(long h, long v), DrawString(const unsigned char *), TextFont(long), TextSize(long);
void SetCursor(void *), InvalRect(const Rect *);
Handle GetCursor(long id), GetResource(long type, long id);
void ChangedResource(Handle), WriteResource(Handle), UpdateResFile(long refNum), ExitToShell(void), SysBeep(long);
long CurResFile(void), PBFlushVolSync(void *);
long TickCount(void), ZeroScrap(void), PutScrap(long len, long type, const void *);
void *QDPort(void), *NewPtrClear(long);
long SetHandleSize(Handle, long), GetHandleSize(Handle), PBOpenSync(void *), PBControlSync(void *);
void BlockMove(const void *, void *, long), MaxApplZone(void), MoreMasters(void), FlushEvents(long);
