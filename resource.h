#ifndef IDC_STATIC
#define IDC_STATIC (-1)
#endif

#define IDI_APP          1
#define IDR_QRCODE       2

// 主窗口控件
#define IDC_STATUS       1001
#define IDC_SUB          1002
#define IDC_TARGETS      1003
#define IDC_USEGW        1004
#define IDC_INTERVAL     1005
#define IDC_RECOVER      1006
#define IDC_COUNTDOWN    1007
#define IDC_FORCE        1008
#define IDC_AUTOSTART    1009
#define IDC_STARTMIN     1010
#define IDC_APPLY        1011
#define IDC_TOGGLE       1012
#define IDC_CHECKNOW     1013
#define IDC_ABOUT        1014
#define IDC_LOG          1015
#define IDC_CLEARLOG     1016
#define IDC_DRYRUN       1017

// 托盘菜单
#define IDM_SHOW         2001
#define IDM_TOGGLE       2002
#define IDM_EXIT         2003
#define IDM_CLEARLOG     2004
#define IDM_TESTSHUTDOWN 2005

// 关于窗口
#define IDABOUT_OK       3001

// 自定义消息
#define WM_CHECKDONE     (WM_APP + 1)
#define WM_FIRSTCHECK    (WM_APP + 2)
#define WM_TRAYICON      (WM_APP + 3)
