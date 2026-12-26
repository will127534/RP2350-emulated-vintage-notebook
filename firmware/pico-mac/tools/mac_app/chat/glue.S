| made by gen_glue.py: do not edit
	.text
	.globl InitGraf
InitGraf:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA86E
	move.l (%sp)+,%d2
	rts
	.globl InitFonts
InitFonts:
	move.l %d2,-(%sp)
	.short 0xA8FE
	move.l (%sp)+,%d2
	rts
	.globl InitWindows
InitWindows:
	move.l %d2,-(%sp)
	.short 0xA912
	move.l (%sp)+,%d2
	rts
	.globl InitMenus
InitMenus:
	move.l %d2,-(%sp)
	.short 0xA930
	move.l (%sp)+,%d2
	rts
	.globl TEInit
TEInit:
	move.l %d2,-(%sp)
	.short 0xA9CC
	move.l (%sp)+,%d2
	rts
	.globl InitDialogs
InitDialogs:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA97B
	move.l (%sp)+,%d2
	rts
	.globl InitCursor
InitCursor:
	move.l %d2,-(%sp)
	.short 0xA850
	move.l (%sp)+,%d2
	rts
	.globl NewWindow
NewWindow:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.l 12(%sp),-(%sp)
	move.l 20(%sp),-(%sp)
	move.l 28(%sp),-(%sp)
	move.b 39(%sp),-(%sp)
	move.w 44(%sp),-(%sp)
	move.l 48(%sp),-(%sp)
	move.b 59(%sp),-(%sp)
	move.l 62(%sp),-(%sp)
	.short 0xA913
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl SetPort
SetPort:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA873
	move.l (%sp)+,%d2
	rts
	.globl NewControl
NewControl:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.l 12(%sp),-(%sp)
	move.l 20(%sp),-(%sp)
	move.l 28(%sp),-(%sp)
	move.b 39(%sp),-(%sp)
	move.w 44(%sp),-(%sp)
	move.w 50(%sp),-(%sp)
	move.w 56(%sp),-(%sp)
	move.w 62(%sp),-(%sp)
	move.l 66(%sp),-(%sp)
	.short 0xA954
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl TENew
TENew:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.l 12(%sp),-(%sp)
	move.l 20(%sp),-(%sp)
	.short 0xA9D2
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl TESetText
TESetText:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	move.l 24(%sp),-(%sp)
	.short 0xA9CF
	move.l (%sp)+,%d2
	rts
	.globl TEInsert
TEInsert:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	move.l 24(%sp),-(%sp)
	.short 0xA9DE
	move.l (%sp)+,%d2
	rts
	.globl TEKey
TEKey:
	move.l %d2,-(%sp)
	move.w 10(%sp),-(%sp)
	move.l 14(%sp),-(%sp)
	.short 0xA9DC
	move.l (%sp)+,%d2
	rts
	.globl TEClick
TEClick:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.b 19(%sp),-(%sp)
	move.l 22(%sp),-(%sp)
	.short 0xA9D4
	move.l (%sp)+,%d2
	rts
	.globl TEIdle
TEIdle:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9DA
	move.l (%sp)+,%d2
	rts
	.globl TEActivate
TEActivate:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9D8
	move.l (%sp)+,%d2
	rts
	.globl TEDeactivate
TEDeactivate:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9D9
	move.l (%sp)+,%d2
	rts
	.globl TEUpdate
TEUpdate:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	.short 0xA9D3
	move.l (%sp)+,%d2
	rts
	.globl TEScroll
TEScroll:
	move.l %d2,-(%sp)
	move.w 10(%sp),-(%sp)
	move.w 16(%sp),-(%sp)
	move.l 20(%sp),-(%sp)
	.short 0xA9DD
	move.l (%sp)+,%d2
	rts
	.globl TESetSelect
TESetSelect:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	move.l 24(%sp),-(%sp)
	.short 0xA9D1
	move.l (%sp)+,%d2
	rts
	.globl TEDelete
TEDelete:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9D7
	move.l (%sp)+,%d2
	rts
	.globl TECut
TECut:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9D6
	move.l (%sp)+,%d2
	rts
	.globl TECopy
TECopy:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9D5
	move.l (%sp)+,%d2
	rts
	.globl TEPaste
TEPaste:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9DB
	move.l (%sp)+,%d2
	rts
	.globl WaitNextEvent
WaitNextEvent:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.w 12(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	move.l 24(%sp),-(%sp)
	move.l 32(%sp),-(%sp)
	.short 0xA860
	moveq #0,%d0
	move.b (%sp)+,%d0
	move.l (%sp)+,%d2
	rts
	.globl SystemTask
SystemTask:
	move.l %d2,-(%sp)
	.short 0xA9B4
	move.l (%sp)+,%d2
	rts
	.globl FindWindow
FindWindow:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.l 10(%sp),-(%sp)
	move.l 18(%sp),-(%sp)
	.short 0xA92C
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl SelectWindow
SelectWindow:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA91F
	move.l (%sp)+,%d2
	rts
	.globl DragWindow
DragWindow:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	move.l 24(%sp),-(%sp)
	.short 0xA925
	move.l (%sp)+,%d2
	rts
	.globl TrackGoAway
TrackGoAway:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.l 10(%sp),-(%sp)
	move.l 18(%sp),-(%sp)
	.short 0xA91E
	moveq #0,%d0
	move.b (%sp)+,%d0
	move.l (%sp)+,%d2
	rts
	.globl BeginUpdate
BeginUpdate:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA922
	move.l (%sp)+,%d2
	rts
	.globl EndUpdate
EndUpdate:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA923
	move.l (%sp)+,%d2
	rts
	.globl SystemClick
SystemClick:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	.short 0xA9B3
	move.l (%sp)+,%d2
	rts
	.globl GlobalToLocal
GlobalToLocal:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA871
	move.l (%sp)+,%d2
	rts
	.globl FindControl
FindControl:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.l 10(%sp),-(%sp)
	move.l 18(%sp),-(%sp)
	move.l 26(%sp),-(%sp)
	.short 0xA96C
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl TrackControl
TrackControl:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.l 10(%sp),-(%sp)
	move.l 18(%sp),-(%sp)
	move.l 26(%sp),-(%sp)
	.short 0xA968
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl SetCtlValue
SetCtlValue:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	.short 0xA963
	move.l (%sp)+,%d2
	rts
	.globl GetCtlValue
GetCtlValue:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.l 10(%sp),-(%sp)
	.short 0xA960
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl SetCtlMax
SetCtlMax:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	.short 0xA965
	move.l (%sp)+,%d2
	rts
	.globl GetCtlMax
GetCtlMax:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.l 10(%sp),-(%sp)
	.short 0xA962
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl HiliteControl
HiliteControl:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	.short 0xA95D
	move.l (%sp)+,%d2
	rts
	.globl DrawControls
DrawControls:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA969
	move.l (%sp)+,%d2
	rts
	.globl NewMenu
NewMenu:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.w 14(%sp),-(%sp)
	move.l 18(%sp),-(%sp)
	.short 0xA931
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl AppendMenu
AppendMenu:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	.short 0xA933
	move.l (%sp)+,%d2
	rts
	.globl AddResMenu
AddResMenu:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	.short 0xA94D
	move.l (%sp)+,%d2
	rts
	.globl InsertMenu
InsertMenu:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	.short 0xA935
	move.l (%sp)+,%d2
	rts
	.globl DrawMenuBar
DrawMenuBar:
	move.l %d2,-(%sp)
	.short 0xA937
	move.l (%sp)+,%d2
	rts
	.globl MenuSelect
MenuSelect:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.l 12(%sp),-(%sp)
	.short 0xA93D
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl MenuKey
MenuKey:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.w 14(%sp),-(%sp)
	.short 0xA93E
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl HiliteMenu
HiliteMenu:
	move.l %d2,-(%sp)
	move.w 10(%sp),-(%sp)
	.short 0xA938
	move.l (%sp)+,%d2
	rts
	.globl GetItem
GetItem:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	move.l 22(%sp),-(%sp)
	.short 0xA946
	move.l (%sp)+,%d2
	rts
	.globl SetItem
SetItem:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	move.l 22(%sp),-(%sp)
	.short 0xA947
	move.l (%sp)+,%d2
	rts
	.globl CheckItem
CheckItem:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	move.b 25(%sp),-(%sp)
	.short 0xA945
	move.l (%sp)+,%d2
	rts
	.globl CountMItems
CountMItems:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.l 10(%sp),-(%sp)
	.short 0xA950
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl DelMenuItem
DelMenuItem:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	.short 0xA952
	move.l (%sp)+,%d2
	rts
	.globl OpenDeskAcc
OpenDeskAcc:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.l 10(%sp),-(%sp)
	.short 0xA9B6
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl SystemEdit
SystemEdit:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.w 12(%sp),-(%sp)
	.short 0xA9C2
	moveq #0,%d0
	move.b (%sp)+,%d0
	move.l (%sp)+,%d2
	rts
	.globl GetNewDialog
GetNewDialog:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.w 14(%sp),-(%sp)
	move.l 18(%sp),-(%sp)
	move.l 26(%sp),-(%sp)
	.short 0xA97C
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl ModalDialog
ModalDialog:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	.short 0xA991
	move.l (%sp)+,%d2
	rts
	.globl GetDItem
GetDItem:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	move.l 22(%sp),-(%sp)
	move.l 30(%sp),-(%sp)
	move.l 38(%sp),-(%sp)
	.short 0xA98D
	move.l (%sp)+,%d2
	rts
	.globl GetIText
GetIText:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	.short 0xA990
	move.l (%sp)+,%d2
	rts
	.globl SetIText
SetIText:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	.short 0xA98F
	move.l (%sp)+,%d2
	rts
	.globl SelIText
SelIText:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.w 18(%sp),-(%sp)
	move.w 24(%sp),-(%sp)
	move.w 30(%sp),-(%sp)
	.short 0xA97E
	move.l (%sp)+,%d2
	rts
	.globl DisposDialog
DisposDialog:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA983
	move.l (%sp)+,%d2
	rts
	.globl ParamText
ParamText:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	move.l 24(%sp),-(%sp)
	move.l 32(%sp),-(%sp)
	.short 0xA98B
	move.l (%sp)+,%d2
	rts
	.globl Alert
Alert:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	move.w 12(%sp),-(%sp)
	move.l 16(%sp),-(%sp)
	.short 0xA985
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl EraseRect
EraseRect:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA8A3
	move.l (%sp)+,%d2
	rts
	.globl FrameRect
FrameRect:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA8A1
	move.l (%sp)+,%d2
	rts
	.globl MoveTo
MoveTo:
	move.l %d2,-(%sp)
	move.w 10(%sp),-(%sp)
	move.w 16(%sp),-(%sp)
	.short 0xA893
	move.l (%sp)+,%d2
	rts
	.globl DrawString
DrawString:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA884
	move.l (%sp)+,%d2
	rts
	.globl TextFont
TextFont:
	move.l %d2,-(%sp)
	move.w 10(%sp),-(%sp)
	.short 0xA887
	move.l (%sp)+,%d2
	rts
	.globl TextSize
TextSize:
	move.l %d2,-(%sp)
	move.w 10(%sp),-(%sp)
	.short 0xA88A
	move.l (%sp)+,%d2
	rts
	.globl SetCursor
SetCursor:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA851
	move.l (%sp)+,%d2
	rts
	.globl GetCursor
GetCursor:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.w 14(%sp),-(%sp)
	.short 0xA9B9
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl InvalRect
InvalRect:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA928
	move.l (%sp)+,%d2
	rts
	.globl GetResource
GetResource:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.l 12(%sp),-(%sp)
	move.w 22(%sp),-(%sp)
	.short 0xA9A0
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl ChangedResource
ChangedResource:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9AA
	move.l (%sp)+,%d2
	rts
	.globl WriteResource
WriteResource:
	move.l %d2,-(%sp)
	move.l 8(%sp),-(%sp)
	.short 0xA9B0
	move.l (%sp)+,%d2
	rts
	.globl UpdateResFile
UpdateResFile:
	move.l %d2,-(%sp)
	move.w 10(%sp),-(%sp)
	.short 0xA999
	move.l (%sp)+,%d2
	rts
	.globl CurResFile
CurResFile:
	move.l %d2,-(%sp)
	subq.l #2,%sp
	.short 0xA994
	move.w (%sp)+,%d0
	ext.l %d0
	move.l (%sp)+,%d2
	rts
	.globl TickCount
TickCount:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	.short 0xA975
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl ExitToShell
ExitToShell:
	move.l %d2,-(%sp)
	.short 0xA9F4
	move.l (%sp)+,%d2
	rts
	.globl SysBeep
SysBeep:
	move.l %d2,-(%sp)
	move.w 10(%sp),-(%sp)
	.short 0xA9C8
	move.l (%sp)+,%d2
	rts
	.globl ZeroScrap
ZeroScrap:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	.short 0xA9FC
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
	.globl PutScrap
PutScrap:
	move.l %d2,-(%sp)
	subq.l #4,%sp
	move.l 12(%sp),-(%sp)
	move.l 20(%sp),-(%sp)
	move.l 28(%sp),-(%sp)
	.short 0xA9FE
	move.l (%sp)+,%d0
	movea.l %d0,%a0
	move.l (%sp)+,%d2
	rts
