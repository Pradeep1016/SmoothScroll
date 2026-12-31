/*
 * SmoothScroll v5.0  -  Display-Sync Physics Engine
 * ===================================================
 * SMOOTHNESS FIX: DwmFlush() syncs every scroll step to the actual
 *   display vblank. No more Sleep() drift. No more "picture picture".
 *   QueryPerformanceCounter measures real dt for time-based friction.
 *
 * ALT+SCROLL FIX: Injects Ctrl+Wheel atomically.
 *   TradingView: wheel=H-zoom, Ctrl+wheel=price(Y)-zoom.
 *   The Ctrl key is pressed/released in the same SendInput batch as the
 *   wheel event, so the exposure is <1 microsecond — zero side-effects.
 *
 * gcc SmoothScroll.c resource.res -o SmoothScroll.exe
 *     -mwindows -luser32 -lshell32 -lgdi32 -ldwmapi -lole32 -luuid -O2
 */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <initguid.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <dwmapi.h>
#include <math.h>
#include <stdio.h>
#include <mmsystem.h>
#include <stdlib.h>

/* ═══════════ COLOURS ══════════════════════════════════════════════ */
#define C_BG     RGB( 13,  14,  20)
#define C_CARD   RGB( 24,  26,  38)
#define C_CARD2  RGB( 34,  36,  54)
#define C_ACCENT RGB(120,  86, 190)
#define C_ACTL   RGB(152, 118, 224)
#define C_GREEN  RGB( 72, 199, 142)
#define C_BLUE   RGB( 56, 182, 255)
#define C_ORAN   RGB(255, 171,  64)
#define C_TEXT   RGB(228, 232, 240)
#define C_SUBT   RGB(124, 130, 158)
#define C_BORD   RGB( 40,  42,  62)
#define C_BORD2  RGB( 56,  58,  82)
#define C_PURP   RGB(120,  86, 190)

/* ═══════════ LAYOUT ════════════════════════════════════════════════ */
#define WW  420
#define WH  640
#define M    20
#define CR   12
#define BR    8

/* ═══════════ IDs ═══════════════════════════════════════════════════ */
#define WM_TRAY    (WM_USER+1)
#define IDM_SHOW   9001
#define IDM_TOGGLE 9002
#define IDM_EXIT   9003
#define TMR_TANIM  1001
#define HOOK_MAGIC 0xBEEFDEAD

/* ═══════════ SETTINGS ══════════════════════════════════════════════ */
typedef struct {
    BOOL  on;
    float spd;
    int   dur;     /* ms: velocity reaches ~1% at this time */
    int   ease;
    BOOL  startup;
    BOOL  alt_ctrl; /* ALT+scroll → Ctrl+wheel for Y-axis zoom */
} Cfg;
static Cfg g = { TRUE, 3.5f, 220, 1, FALSE, TRUE };

/* ═══════════════════════════════════════════════════════════════════
   PHYSICS ENGINE v5.0
   ────────────────────────────────────────────────────────────────
   Frame clock: DwmFlush() → waits for display vblank.
                This gives frame-perfect, jitter-free timing.
   Frame time:  QueryPerformanceCounter measures real dt.
   Friction:    exp(-4.6 * dt / dur) applied each real frame.
   Two channels:
     gVel  → plain WM_MOUSEWHEEL  (normal scroll)
     gVelH → Ctrl-wrapped WHEEL   (ALT+scroll → TradingView Y-zoom)
   ═══════════════════════════════════════════════════════════════════ */
#define MIN_VEL   0.5   /* stop threshold (wheel units) */
/* Reference frame time (ms) for impulse pre-scaling */
#define REF_DT   16.67

static HHOOK            gHook;
static CRITICAL_SECTION gCS;
static double gVel =0, gVelH=0;
static double gAcc =0, gAccH=0;
static BOOL   gRun =FALSE;

/* Per-frame friction from settings + actual dt */
static double friction_dt(double dt) {
    double f = exp(-4.6 * dt / (double)g.dur);
    switch(g.ease) {
        case 0: { double x=dt/REF_DT; f=fmin(f*(1.0+0.22*x),0.99); break; }
        case 2: { double x=dt/REF_DT; f*=pow(0.70,x);              break; }
        default: break;
    }
    if(f<0.12) f=0.12;
    if(f>0.99) f=0.99;
    return f;
}

/* Inject smooth vertical wheel — plain (modifier state is live) */
static void v_wheel(int d) {
    INPUT i={0}; i.type=INPUT_MOUSE;
    i.mi.dwFlags=MOUSEEVENTF_WHEEL;
    i.mi.mouseData=(DWORD)((int)d);
    i.mi.dwExtraInfo=(ULONG_PTR)HOOK_MAGIC;
    SendInput(1,&i,sizeof(i));
}

/* Inject Ctrl+Wheel atomically in ONE SendInput batch.
   The Ctrl key is pressed and released in the same call (~1µs exposure).
   TradingView (and most charting apps) treat Ctrl+wheel as Y-axis zoom. */
static void ctrl_v_wheel(int d) {
    INPUT ip[3]={0};
    ip[0].type=INPUT_KEYBOARD; ip[0].ki.wVk=VK_CONTROL;
    ip[1].type=INPUT_MOUSE;    ip[1].mi.dwFlags=MOUSEEVENTF_WHEEL;
    ip[1].mi.mouseData=(DWORD)((int)d);
    ip[1].mi.dwExtraInfo=(ULONG_PTR)HOOK_MAGIC;
    ip[2].type=INPUT_KEYBOARD; ip[2].ki.wVk=VK_CONTROL;
    ip[2].ki.dwFlags=KEYEVENTF_KEYUP;
    SendInput(3,ip,sizeof(INPUT));
}

static DWORD WINAPI phys_thread(LPVOID p) {
    (void)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);

    for(;;) {
        /* ── Sync to display vblank ── eliminates all timer jitter */
        DwmFlush();

        QueryPerformanceCounter(&t1);
        double dt = (double)(t1.QuadPart - t0.QuadPart)
                    / (double)freq.QuadPart * 1000.0;
        t0 = t1;
        if(dt < 0.5)  dt = 0.5;
        if(dt > 80.0) dt = 80.0;

        double f = friction_dt(dt);

        EnterCriticalSection(&gCS);
        gVel  *= f; gVelH *= f;
        double vel=gVel, velH=gVelH;
        BOOL stop=(fabs(vel)<MIN_VEL && fabs(velH)<MIN_VEL);
        if(stop){ gVel=gVelH=gAcc=gAccH=0.0; gRun=FALSE; }
        else { gAcc+=vel; gAccH+=velH; }
        int sv=stop?0:(int)gAcc;
        int sh=stop?0:(int)gAccH;
        if(!stop){ gAcc-=(double)sv; gAccH-=(double)sh; }
        LeaveCriticalSection(&gCS);

        if(stop) break;
        if(sv) v_wheel(sv);
        if(sh) ctrl_v_wheel(sh);
    }
    return 0;
}

static LRESULT CALLBACK hook_proc(int n, WPARAM w, LPARAM l) {
    if(n==HC_ACTION && w==WM_MOUSEWHEEL && g.on) {
        MSLLHOOKSTRUCT *mhs=(MSLLHOOKSTRUCT*)l;
        if(mhs->dwExtraInfo==(ULONG_PTR)HOOK_MAGIC)
            return CallNextHookEx(gHook,n,w,l);

        SHORT raw=(SHORT)HIWORD(mhs->mouseData);

        /* Pre-scale impulse using reference 60Hz frame (ensures total
           sent ≈ raw*spd regardless of actual display refresh rate) */
        double f_ref = friction_dt(REF_DT);
        double imp   = (double)raw * (double)g.spd * (1.0 - f_ref);

        /* ALT held → Ctrl-wheel channel (Y-axis zoom in TradingView) */
        BOOL alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;

        EnterCriticalSection(&gCS);
        if(g.alt_ctrl && alt) gVelH += imp;
        else                   gVel  += imp;
        BOOL ns=!gRun; if(ns) gRun=TRUE;
        LeaveCriticalSection(&gCS);

        if(ns){
            HANDLE t=CreateThread(NULL,0,phys_thread,NULL,0,NULL);
            if(t) CloseHandle(t);
        }
        return 1;
    }
    return CallNextHookEx(gHook,n,w,l);
}

/* ═══════════ UI ════════════════════════════════════════════════════ */
static HWND  gWnd;
static HFONT gFBig,gFLbl,gFVal,gFSm;
static HICON gIcon = NULL;
static HICON gIconSm = NULL;
static UINT  g_wmTaskbarCreated = 0;
static int   gHov=-1;
static BOOL  gDragS=FALSE,gDragD=FALSE;
static double gTogA=1.0;

enum { CTL_TOG=0,CTL_SPD,CTL_DUR,CTL_E0,CTL_E1,CTL_E2,
       CTL_STRT,CTL_ALT,CTL_TRAY, NCTL };
static RECT gCR[NCTL];

/* Ensure Start Menu shortcut exists so SmoothScroll shows in the Start Menu and Search */
static void ensure_shortcuts(void) {
    wchar_t programsPath[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, programsPath))) {
        wchar_t shortcutPath[MAX_PATH];
        swprintf(shortcutPath, MAX_PATH, L"%s\\SmoothScroll.lnk", programsPath);

        wchar_t exePath[MAX_PATH];
        GetModuleFileNameW(NULL, exePath, MAX_PATH);

        HRESULT hr = CoInitialize(NULL);
        IShellLinkW *psl = NULL;
        if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void**)&psl))) {
            psl->lpVtbl->SetPath(psl, exePath);
            psl->lpVtbl->SetDescription(psl, L"SmoothScroll - Display-Sync Physics Scrolling Engine");
            wchar_t workingDir[MAX_PATH];
            lstrcpyW(workingDir, exePath);
            wchar_t *slash = wcsrchr(workingDir, L'\\');
            if (slash) *slash = L'\0';
            psl->lpVtbl->SetWorkingDirectory(psl, workingDir);
            psl->lpVtbl->SetIconLocation(psl, exePath, 0);

            IPersistFile *ppf = NULL;
            if (SUCCEEDED(psl->lpVtbl->QueryInterface(psl, &IID_IPersistFile, (void**)&ppf))) {
                ppf->lpVtbl->Save(ppf, shortcutPath, TRUE);
                ppf->lpVtbl->Release(ppf);
            }
            psl->lpVtbl->Release(psl);
        }
        if (SUCCEEDED(hr)) CoUninitialize();
    }
}

/* ═══════════ ICON ═══════════════════════════════════════════════════ */
static HICON make_icon(int sz) {
    BITMAPINFO bmi = {0};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = sz;
    bmi.bmiHeader.biHeight = -sz; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    DWORD *px = NULL;
    HDC sdc = GetDC(NULL);
    HBITMAP bmp = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, (void**)&px, NULL, 0);
    HDC dc = CreateCompatibleDC(sdc);
    ReleaseDC(NULL, sdc);
    HBITMAP ob = (HBITMAP)SelectObject(dc, bmp);

    // Start with fully transparent pixels
    memset(px, 0, sz * sz * sizeof(DWORD));

    int pad = sz >= 32 ? 3 : 1;
    int bx = pad + sz / 10, by = pad, bw = sz - (pad + sz / 10) * 2, bh = sz - pad * 2;
    int cr = bw / 2;

    // Body fill (dark translucent glass)
    HBRUSH bg = CreateSolidBrush(RGB(28, 18, 48));
    HPEN bp = CreatePen(PS_SOLID, sz >= 32 ? 2 : 1, RGB(168, 85, 247)); // High-contrast glowing violet border
    HBRUSH obg = (HBRUSH)SelectObject(dc, bg);
    HPEN obp = (HPEN)SelectObject(dc, bp);
    RoundRect(dc, bx, by, bx + bw, by + bh, cr, cr);
    SelectObject(dc, obg); DeleteObject(bg);
    SelectObject(dc, obp); DeleteObject(bp);

    // Middle scroll wheel (vibrant neon cyan - clearly visible on dark and light backgrounds)
    int midx = bx + bw / 2;
    int ww = max(2, sz / 7);
    int wh = max(4, sz / 3);
    int wx = midx - ww / 2;
    int wy = by + (sz >= 32 ? 5 : 2);
    HBRUSH wb = CreateSolidBrush(RGB(34, 211, 238));
    SelectObject(dc, wb);
    SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, wx, wy, wx + ww, wy + wh, 2, 2);
    DeleteObject(wb);

    if (sz >= 32) {
        HPEN ap = CreatePen(PS_SOLID, 1, RGB(56, 189, 248));
        HPEN oap = (HPEN)SelectObject(dc, ap);
        int ay = wy + wh + 4;
        MoveToEx(dc, midx - 4, ay, NULL); LineTo(dc, midx, ay + 3); LineTo(dc, midx + 4, ay);
        SelectObject(dc, oap); DeleteObject(ap);
    }

    SelectObject(dc, ob);
    DeleteDC(dc);

    // Build 1-bit AND mask for true transparency
    int mask_rb = ((sz + 31) / 32) * 4;
    int msz = mask_rb * sz;
    BYTE *md = (BYTE*)calloc(msz, 1);

    for (int y = 0; y < sz; y++) {
        for (int x = 0; x < sz; x++) {
            int idx = y * sz + x;
            DWORD color = px[idx] & 0x00FFFFFF;
            if (color == 0) {
                // Transparent pixel: set mask bit to 1, alpha to 0
                int byte_idx = y * mask_rb + (x / 8);
                int bit_idx = 7 - (x % 8);
                md[byte_idx] |= (1 << bit_idx);
            } else {
                // Opaque pixel: set alpha to 0xFF
                px[idx] |= 0xFF000000;
            }
        }
    }

    HBITMAP mask = CreateBitmap(sz, sz, 1, 1, md);
    free(md);

    ICONINFO ii = {TRUE, 0, 0, mask, bmp};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(bmp);
    return icon;
}

/* ═══════════ GDI HELPERS ═══════════════════════════════════════════ */
static HFONT mkf(int pt,int w2,const wchar_t*f){
    HDC dc=GetDC(NULL);
    int h=-MulDiv(pt,GetDeviceCaps(dc,LOGPIXELSY),72);
    ReleaseDC(NULL,dc);
    return CreateFontW(h,0,0,0,w2,0,0,0,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,FF_DONTCARE,f);
}
static void rr(HDC dc,int x,int y,int w2,int h,int r,COLORREF f,COLORREF b){
    HBRUSH fb=CreateSolidBrush(f);
    HPEN   fp=b?CreatePen(PS_SOLID,1,b):(HPEN)GetStockObject(NULL_PEN);
    SelectObject(dc,fb); SelectObject(dc,fp);
    RoundRect(dc,x,y,x+w2,y+h,r*2,r*2);
    DeleteObject(fb); if(b)DeleteObject(fp);
}
static void dt(HDC dc,const wchar_t*s,int x,int y,int w2,int h,
               COLORREF c,HFONT f,UINT fmt){
    SetTextColor(dc,c); SetBkMode(dc,TRANSPARENT);
    HFONT of=(HFONT)SelectObject(dc,f);
    RECT r={x,y,x+w2,y+h}; DrawTextW(dc,s,-1,&r,fmt);
    SelectObject(dc,of);
}
static void circ(HDC dc,int cx,int cy,int r,COLORREF c){
    HBRUSH b=CreateSolidBrush(c);
    SelectObject(dc,b); SelectObject(dc,GetStockObject(NULL_PEN));
    Ellipse(dc,cx-r,cy-r,cx+r,cy+r); DeleteObject(b);
}
static void hl(HDC dc,int x1,int y1,int x2,COLORREF c){
    HPEN p=CreatePen(PS_SOLID,1,c); HPEN op=(HPEN)SelectObject(dc,p);
    MoveToEx(dc,x1,y1,NULL); LineTo(dc,x2,y1);
    SelectObject(dc,op); DeleteObject(p);
}

/* ═══════════ CONTROLS ══════════════════════════════════════════════ */
static void draw_toggle(HDC dc,int x,int y){
    double a=gTogA;
    BYTE r2=(BYTE)(52+(72-52)*a),g2=(BYTE)(54+(199-54)*a),b2=(BYTE)(76+(142-76)*a);
    rr(dc,x,y,58,30,15,RGB(r2,g2,b2),0);
    int m2=4,tr=15-m2-1,cxl=x+m2+tr,cxr=x+58-m2-tr;
    circ(dc,(int)(cxl+(cxr-cxl)*a),y+15,tr,RGB(255,255,255));
    if(a>0.5) circ(dc,(int)(cxl+(cxr-cxl)*a),y+15,4,C_GREEN);
}
static void draw_slider(HDC dc,int x,int y,int w2,double val,BOOL act){
    rr(dc,x,y-3,w2,6,3,C_BORD,0);
    int fw=(int)(w2*val); if(fw>4) rr(dc,x,y-3,fw,6,3,C_ACCENT,0);
    circ(dc,x+fw,y,act?11:9,act?C_ACTL:C_ACCENT);
    circ(dc,x+fw,y,4,C_TEXT);
}
static void draw_pill(HDC dc,int x,int y,int w2,int h,
                      const wchar_t*t,BOOL act,BOOL hov2){
    COLORREF bg=act?C_ACCENT:(hov2?C_CARD2:C_CARD);
    COLORREF bc=act?C_ACTL:(hov2?C_ACTL:C_BORD);
    COLORREF tc=act?C_TEXT:(hov2?C_TEXT:C_SUBT);
    rr(dc,x,y,w2,h,h/2,bg,bc);
    dt(dc,t,x,y,w2,h,tc,gFVal,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
}
static void draw_chk(HDC dc,int x,int y,int sz,BOOL chk,BOOL hov2,COLORREF acc){
    COLORREF bg=chk?acc:(hov2?C_CARD2:C_CARD);
    COLORREF bc=chk?acc:(hov2?acc:C_BORD);
    rr(dc,x,y,sz,sz,5,bg,bc);
    if(chk){
        HPEN p=CreatePen(PS_SOLID,2,C_TEXT); HPEN op=(HPEN)SelectObject(dc,p);
        MoveToEx(dc,x+4,y+sz/2,NULL);
        LineTo(dc,x+sz/2-1,y+sz-5);
        LineTo(dc,x+sz-4,y+4);
        SelectObject(dc,op); DeleteObject(p);
    }
}

/* ═══════════ PAINT ═════════════════════════════════════════════════ */
static void paint(HDC dc){
    RECT full={0,0,WW,WH}; HBRUSH bgb=CreateSolidBrush(C_BG);
    FillRect(dc,&full,bgb); DeleteObject(bgb);
    for(int i=0;i<4;i++){
        HPEN p=CreatePen(PS_SOLID,1,RGB(120-i*12,86-i*8,190-i*15));
        HPEN op=(HPEN)SelectObject(dc,p);
        MoveToEx(dc,0,i,NULL); LineTo(dc,WW,i);
        SelectObject(dc,op); DeleteObject(p);
    }

    /* Header */
    rr(dc,M,20,54,54,14,C_CARD,C_BORD);
    DrawIconEx(dc,M+11,31,gIcon,32,32,0,NULL,DI_NORMAL);
    dt(dc,L"SmoothScroll",M+64,22,240,26,C_TEXT,gFBig,DT_LEFT|DT_TOP|DT_SINGLELINE);
    dt(dc,L"Display-sync physics engine  \u2022  Windows 10/11",
       M+64,52,300,18,C_SUBT,gFSm,DT_LEFT|DT_TOP|DT_SINGLELINE);
    rr(dc,WW-M-72,22,72,20,10,g.on?RGB(25,55,40):C_CARD,g.on?C_GREEN:C_SUBT);
    dt(dc,g.on?L"  ACTIVE  ":L"  PAUSED  ",WW-M-72,22,72,20,
       g.on?C_GREEN:C_SUBT,gFSm,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    hl(dc,M,86,WW-M,C_BORD);
    int y=100;

    /* Card 1: Toggle */
    rr(dc,M,y,WW-M*2,74,CR,C_CARD,gHov==CTL_TOG?C_BORD2:C_BORD);
    dt(dc,L"Smooth Scrolling",M+16,y+10,220,22,C_TEXT,gFLbl,DT_LEFT|DT_TOP|DT_SINGLELINE);
    dt(dc,g.on?L"DwmFlush sync  \u2014  frame-perfect, zero stutter":L"Scrolling paused",
       M+16,y+34,340,18,C_SUBT,gFSm,DT_LEFT|DT_TOP|DT_SINGLELINE);
    draw_toggle(dc,WW-M-16-58,y+22);
    { RECT r2={WW-M-16-58,y+22,WW-M-16,y+52}; gCR[CTL_TOG]=r2; }
    y+=84;

    /* Card 2: Speed */
    rr(dc,M,y,WW-M*2,84,CR,C_CARD,C_BORD);
    dt(dc,L"Scroll Speed",M+16,y+12,200,20,C_TEXT,gFLbl,DT_LEFT|DT_TOP|DT_SINGLELINE);
    { wchar_t b[16]; swprintf(b,16,L"%.1f\u00d7",g.spd);
      dt(dc,b,WW-M-16-64,y+12,64,20,C_ACCENT,gFLbl,DT_RIGHT|DT_TOP|DT_SINGLELINE); }
    dt(dc,L"Lines scrolled per wheel notch",M+16,y+34,280,18,C_SUBT,gFSm,DT_LEFT|DT_TOP|DT_SINGLELINE);
    int slx=M+20,slw=WW-M*2-40,sly=y+66;
    draw_slider(dc,slx,sly,slw,(g.spd-1.f)/(8.f-1.f),gHov==CTL_SPD||gDragS);
    { RECT r2={slx-14,sly-14,slx+slw+14,sly+14}; gCR[CTL_SPD]=r2; }
    y+=94;

    /* Card 3: Duration */
    rr(dc,M,y,WW-M*2,84,CR,C_CARD,C_BORD);
    dt(dc,L"Glide Duration",M+16,y+12,200,20,C_TEXT,gFLbl,DT_LEFT|DT_TOP|DT_SINGLELINE);
    { wchar_t b[16]; swprintf(b,16,L"%d ms",g.dur);
      dt(dc,b,WW-M-16-64,y+12,64,20,C_ACCENT,gFLbl,DT_RIGHT|DT_TOP|DT_SINGLELINE); }
    dt(dc,L"Time for velocity to reach 1% of start",M+16,y+34,300,18,C_SUBT,gFSm,DT_LEFT|DT_TOP|DT_SINGLELINE);
    int dly=y+66;
    draw_slider(dc,slx,dly,slw,(g.dur-80.0)/(400.0-80.0),gHov==CTL_DUR||gDragD);
    { RECT r2={slx-14,dly-14,slx+slw+14,dly+14}; gCR[CTL_DUR]=r2; }
    y+=94;

    /* Card 4: Easing */
    rr(dc,M,y,WW-M*2,82,CR,C_CARD,C_BORD);
    dt(dc,L"Easing Style",M+16,y+10,200,20,C_TEXT,gFLbl,DT_LEFT|DT_TOP|DT_SINGLELINE);
    dt(dc,L"Friction curve shape",M+16,y+32,200,18,C_SUBT,gFSm,DT_LEFT|DT_TOP|DT_SINGLELINE);
    int pw=(WW-M*2-52)/3,ph=28,epy=y+52,epx=M+16;
    draw_pill(dc,epx,         epy,pw,ph,L"Smooth",  g.ease==0,gHov==CTL_E0);
    draw_pill(dc,epx+pw+10,   epy,pw,ph,L"Natural", g.ease==1,gHov==CTL_E1);
    draw_pill(dc,epx+pw*2+20, epy,pw,ph,L"Snappy",  g.ease==2,gHov==CTL_E2);
    { RECT r2={epx,        epy,epx+pw,       epy+ph}; gCR[CTL_E0]=r2; }
    { RECT r2={epx+pw+10,  epy,epx+pw*2+10,  epy+ph}; gCR[CTL_E1]=r2; }
    { RECT r2={epx+pw*2+20,epy,epx+pw*3+20,  epy+ph}; gCR[CTL_E2]=r2; }
    y+=92;

    /* Card 5: Options */
    rr(dc,M,y,WW-M*2,100,CR,C_CARD,C_BORD);
    /* Row A: Startup */
    draw_chk(dc,M+16,y+14,24,g.startup,gHov==CTL_STRT,C_ACCENT);
    dt(dc,L"Start with Windows",M+16+32,y+6,240,22,C_TEXT,gFLbl,DT_LEFT|DT_TOP|DT_SINGLELINE);
    dt(dc,L"Run automatically at login",M+16+32,y+28,240,18,C_SUBT,gFSm,DT_LEFT|DT_TOP|DT_SINGLELINE);
    { RECT r2={M+8,y+4,WW-M-8,y+48}; gCR[CTL_STRT]=r2; }
    hl(dc,M+16,y+50,WW-M-16,C_BORD);
    /* Row B: ALT+Ctrl mode */
    draw_chk(dc,M+16,y+60,24,g.alt_ctrl,gHov==CTL_ALT,C_ORAN);
    dt(dc,L"ALT + Scroll \u2192 Ctrl+Wheel",M+16+32,y+52,280,22,C_TEXT,gFLbl,DT_LEFT|DT_TOP|DT_SINGLELINE);
    dt(dc,L"Y-axis zoom in TradingView, charts & maps",
       M+16+32,y+74,310,18,C_SUBT,gFSm,DT_LEFT|DT_TOP|DT_SINGLELINE);
    { RECT r2={M+8,y+50,WW-M-8,y+96}; gCR[CTL_ALT]=r2; }
    y+=110;

    /* Footer */
    hl(dc,M,y,WW-M,C_BORD); y+=12;
    BOOL bhov=(gHov==CTL_TRAY);
    rr(dc,M,y,174,40,BR,bhov?C_CARD2:C_CARD,bhov?C_ACTL:C_BORD);
    dt(dc,L"\u2193  Minimize to Tray",M,y,174,40,
       bhov?C_TEXT:C_SUBT,gFVal,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    { RECT r2={M,y,M+174,y+40}; gCR[CTL_TRAY]=r2; }
    dt(dc,L"v5.0  DwmFlush sync",WW-M-184,y,184,40,
       C_SUBT,gFSm,DT_RIGHT|DT_VCENTER|DT_SINGLELINE);
}

/* ═══════════ TRAY ════════════════════════════════════════════════== */
static void tray_add(BOOL bal){
    NOTIFYICONDATAW n={0}; n.cbSize=sizeof(n);
    n.hWnd=gWnd; n.uID=1; n.uFlags=NIF_MESSAGE|NIF_ICON|NIF_TIP;
    n.uCallbackMessage=WM_TRAY; n.hIcon=gIconSm ? gIconSm : gIcon;
    lstrcpyW(n.szTip,L"SmoothScroll \x2014 Click to open, right-click for menu");
    if(bal){ n.uFlags|=NIF_INFO; n.dwInfoFlags=NIIF_INFO;
        lstrcpyW(n.szInfoTitle,L"SmoothScroll is Active");
        lstrcpyW(n.szInfo,L"Click tray icon to open settings anytime.\nRight-click for quick actions."); }
    Shell_NotifyIconW(NIM_ADD,&n);
}
static void tray_del(void){
    NOTIFYICONDATAW n={0}; n.cbSize=sizeof(n); n.hWnd=gWnd; n.uID=1;
    Shell_NotifyIconW(NIM_DELETE,&n);
}
static void tray_menu(void){
    HMENU m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING,IDM_SHOW,  L"\u2699  Open Settings");
    AppendMenuW(m,MF_STRING,IDM_TOGGLE,g.on?L"\u23f8  Pause":L"\u25b6  Resume");
    AppendMenuW(m,MF_SEPARATOR,0,NULL);
    AppendMenuW(m,MF_STRING,IDM_EXIT,  L"\u00d7  Exit");
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(gWnd);
    TrackPopupMenu(m,TPM_RIGHTBUTTON,pt.x,pt.y,0,gWnd,NULL);
    PostMessageW(gWnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

/* ═══════════ REGISTRY ══════════════════════════════════════════════ */
#define REGK L"Software\\SmoothScroll"
static void reg_save(void){
    HKEY k; if(RegCreateKeyExW(HKEY_CURRENT_USER,REGK,0,NULL,0,KEY_SET_VALUE,NULL,&k,NULL)) return;
    DWORD v;
    v=g.on;       RegSetValueExW(k,L"On",       0,REG_DWORD,(BYTE*)&v,4);
    v=g.dur;      RegSetValueExW(k,L"Duration", 0,REG_DWORD,(BYTE*)&v,4);
    v=g.ease;     RegSetValueExW(k,L"Easing",   0,REG_DWORD,(BYTE*)&v,4);
    v=g.startup;  RegSetValueExW(k,L"Startup",  0,REG_DWORD,(BYTE*)&v,4);
    v=g.alt_ctrl; RegSetValueExW(k,L"AltCtrl",  0,REG_DWORD,(BYTE*)&v,4);
                  RegSetValueExW(k,L"Speed",    0,REG_BINARY,(BYTE*)&g.spd,4);
    RegCloseKey(k);
    HKEY rk;
    if(!RegOpenKeyExW(HKEY_CURRENT_USER,
       L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",0,KEY_SET_VALUE,&rk)){
        if(g.startup){
            wchar_t path[MAX_PATH],val[MAX_PATH+4];
            GetModuleFileNameW(NULL,path,MAX_PATH);
            swprintf(val,MAX_PATH+4,L"\"%s\"",path);
            RegSetValueExW(rk,L"SmoothScroll",0,REG_SZ,(BYTE*)val,(lstrlenW(val)+1)*2);
            ensure_shortcuts();
        } else {
            RegDeleteValueW(rk,L"SmoothScroll");
            wchar_t programsPath[MAX_PATH];
            if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, programsPath))) {
                wchar_t shortcutPath[MAX_PATH];
                swprintf(shortcutPath, MAX_PATH, L"%s\\SmoothScroll.lnk", programsPath);
                DeleteFileW(shortcutPath);
            }
        }
        RegCloseKey(rk);
    }
}
static void reg_load(void){
    HKEY k; if(RegOpenKeyExW(HKEY_CURRENT_USER,REGK,0,KEY_QUERY_VALUE,&k)) return;
    DWORD sz=sizeof(DWORD),v;
    if(!RegQueryValueExW(k,L"On",      NULL,NULL,(BYTE*)&v,&sz) && sz==sizeof(DWORD)) g.on=(v!=0);
    sz=sizeof(DWORD); if(!RegQueryValueExW(k,L"Duration",NULL,NULL,(BYTE*)&v,&sz) && sz==sizeof(DWORD)) g.dur=(int)v;
    sz=sizeof(DWORD); if(!RegQueryValueExW(k,L"Easing",  NULL,NULL,(BYTE*)&v,&sz) && sz==sizeof(DWORD)) g.ease=(int)v;
    sz=sizeof(DWORD); if(!RegQueryValueExW(k,L"Startup", NULL,NULL,(BYTE*)&v,&sz) && sz==sizeof(DWORD)) g.startup=(v!=0);
    sz=sizeof(DWORD); if(!RegQueryValueExW(k,L"AltCtrl", NULL,NULL,(BYTE*)&v,&sz) && sz==sizeof(DWORD)) g.alt_ctrl=(v!=0);
    float spd=g.spd;
    sz=sizeof(float); if(!RegQueryValueExW(k,L"Speed",NULL,NULL,(BYTE*)&spd,&sz) && sz==sizeof(float) && isfinite(spd)) g.spd=spd;
    RegCloseKey(k);
    if(g.spd<1.0f) g.spd=1.0f;
    if(g.spd>8.0f) g.spd=8.0f;
    if(g.dur<80)   g.dur=80;
    if(g.dur>400)  g.dur=400;
    if(g.ease<0 || g.ease>2) g.ease=1;
    gTogA=g.on?1.0:0.0;
}

/* ═══════════ WINDOW PROC ═══════════════════════════════════════════ */
static void on_click(POINT pt){
    for(int i=0;i<NCTL;i++){
        if(!PtInRect(&gCR[i],pt)) continue;
        switch(i){
        case CTL_TOG:  g.on=!g.on; SetTimer(gWnd,TMR_TANIM,14,NULL); break;
        case CTL_E0:   g.ease=0; break;
        case CTL_E1:   g.ease=1; break;
        case CTL_E2:   g.ease=2; break;
        case CTL_STRT: g.startup=!g.startup;   break;
        case CTL_ALT:  g.alt_ctrl=!g.alt_ctrl; break;
        case CTL_TRAY: ShowWindow(gWnd,SW_HIDE); return;
        }
        reg_save(); InvalidateRect(gWnd,NULL,FALSE); return;
    }
}
static LRESULT CALLBACK WndProc(HWND hw,UINT msg,WPARAM wp,LPARAM lp){
    if(msg == g_wmTaskbarCreated && g_wmTaskbarCreated != 0){
        tray_add(FALSE);
        return 0;
    }
    switch(msg){
    case WM_CREATE:{
        BOOL dark=TRUE; DwmSetWindowAttribute(hw,20,&dark,sizeof(dark));
        DWORD c=2; DwmSetWindowAttribute(hw,33,&c,sizeof(c));
        SendMessageW(hw,WM_SETICON,ICON_SMALL,(LPARAM)(gIconSm ? gIconSm : gIcon));
        SendMessageW(hw,WM_SETICON,ICON_BIG,  (LPARAM)gIcon);
        return 0;
    }
    case WM_PAINT:{
        PAINTSTRUCT ps; HDC dc=BeginPaint(hw,&ps);
        HDC mdc=CreateCompatibleDC(dc);
        HBITMAP bmp=CreateCompatibleBitmap(dc,WW,WH);
        HBITMAP ob=(HBITMAP)SelectObject(mdc,bmp);
        paint(mdc);
        BitBlt(dc,0,0,WW,WH,mdc,0,0,SRCCOPY);
        SelectObject(mdc,ob); DeleteObject(bmp); DeleteDC(mdc);
        EndPaint(hw,&ps); return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE:{
        POINT pt={(short)LOWORD(lp),(short)HIWORD(lp)};
        int sx=M+20,sw=WW-M*2-40;
        if(gDragS){
            double v=(double)(pt.x-sx)/sw; if(v<0)v=0;if(v>1)v=1;
            g.spd=(float)(1.0+v*7.0); reg_save(); InvalidateRect(hw,NULL,FALSE);
        }else if(gDragD){
            double v=(double)(pt.x-sx)/sw; if(v<0)v=0;if(v>1)v=1;
            g.dur=(int)(80+v*320); reg_save(); InvalidateRect(hw,NULL,FALSE);
        }else{
            int old=gHov; gHov=-1;
            for(int i=0;i<NCTL;i++) if(PtInRect(&gCR[i],pt)){gHov=i;break;}
            if(gHov!=old) InvalidateRect(hw,NULL,FALSE);
            TRACKMOUSEEVENT tm={sizeof(tm),TME_LEAVE,hw,0}; TrackMouseEvent(&tm);
        }
        if(gDragS||gDragD||gHov==CTL_SPD||gHov==CTL_DUR)
            SetCursor(LoadCursorW(NULL,IDC_SIZEWE));
        else if(gHov>=0) SetCursor(LoadCursorW(NULL,IDC_HAND));
        else             SetCursor(LoadCursorW(NULL,IDC_ARROW));
        return 0;
    }
    case WM_MOUSELEAVE:
        if(gHov!=-1){gHov=-1;InvalidateRect(hw,NULL,FALSE);} return 0;
    case WM_LBUTTONDOWN:{
        POINT pt={(short)LOWORD(lp),(short)HIWORD(lp)};
        int sx=M+20,sw=WW-M*2-40;
        if(PtInRect(&gCR[CTL_SPD],pt)){
            gDragS=TRUE;SetCapture(hw);
            double v=(double)(pt.x-sx)/sw; if(v<0)v=0;if(v>1)v=1;
            g.spd=(float)(1.0+v*7.0); reg_save(); InvalidateRect(hw,NULL,FALSE);
        }else if(PtInRect(&gCR[CTL_DUR],pt)){
            gDragD=TRUE;SetCapture(hw);
            double v=(double)(pt.x-sx)/sw; if(v<0)v=0;if(v>1)v=1;
            g.dur=(int)(80+v*320); reg_save(); InvalidateRect(hw,NULL,FALSE);
        }else on_click(pt);
        return 0;
    }
    case WM_LBUTTONUP:
        if(gDragS||gDragD){gDragS=gDragD=FALSE;ReleaseCapture();}
        return 0;
    case WM_TIMER:
        if(wp==TMR_TANIM){
            double target=g.on?1.0:0.0,diff=target-gTogA;
            if(fabs(diff)<0.02){gTogA=target;KillTimer(hw,TMR_TANIM);}
            else gTogA+=diff*0.22;
            InvalidateRect(hw,NULL,FALSE);
        }
        return 0;
    case WM_TRAY:
        if(lp==WM_RBUTTONUP || lp==WM_CONTEXTMENU){
            tray_menu();
        }else if(lp==WM_LBUTTONUP){
            if(IsWindowVisible(hw) && !IsIconic(hw)){
                ShowWindow(hw,SW_HIDE);
            }else{
                ShowWindow(hw,SW_RESTORE);
                SetForegroundWindow(hw);
            }
        }else if(lp==WM_LBUTTONDBLCLK){
            ShowWindow(hw,SW_RESTORE);
            SetForegroundWindow(hw);
        }
        return 0;
    case WM_COMMAND:
        switch(LOWORD(wp)){
        case IDM_EXIT:   DestroyWindow(hw); break;
        case IDM_SHOW:   ShowWindow(hw,SW_RESTORE);SetForegroundWindow(hw); break;
        case IDM_TOGGLE: g.on=!g.on;gTogA=g.on?1.0:0.0;reg_save();InvalidateRect(hw,NULL,FALSE); break;
        }
        return 0;
    case WM_SYSCOMMAND:
        if((wp&0xFFF0)==SC_MINIMIZE){ShowWindow(hw,SW_HIDE);return 0;} break;
    case WM_CLOSE: ShowWindow(hw,SW_HIDE); return 0;
    case WM_DESTROY:
        tray_del();
        if(gHook){UnhookWindowsHookEx(gHook);gHook=NULL;}
        DeleteObject(gFBig);DeleteObject(gFLbl);DeleteObject(gFVal);DeleteObject(gFSm);
        if(gIcon) DestroyIcon(gIcon);
        if(gIconSm && gIconSm != gIcon) DestroyIcon(gIconSm);
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hw,msg,wp,lp);
}

/* ═══════════ WINMAIN ═══════════════════════════════════════════════ */
int WINAPI WinMain(HINSTANCE hI,HINSTANCE hP,LPSTR lC,int nS){
    (void)hP;(void)lC;(void)nS;
    HANDLE mtx=CreateMutexW(NULL,TRUE,L"SmoothScrollV5Mutex");
    if(GetLastError()==ERROR_ALREADY_EXISTS){
        HWND existing=FindWindowW(L"SSv5",NULL);
        if(existing){
            ShowWindow(existing,SW_RESTORE);
            SetForegroundWindow(existing);
        }else{
            MessageBoxW(NULL,
                L"SmoothScroll is already running!\n\n"
                L"Look for the icon in your system tray (^ arrow at bottom-right).\n"
                L"Click the icon to open settings.",
                L"SmoothScroll",MB_ICONINFORMATION);
        }
        if(mtx) CloseHandle(mtx);
        return 0;
    }
    InitializeCriticalSection(&gCS);
    reg_load();

    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    gFBig=mkf(17,700,L"Segoe UI");
    gFLbl=mkf(11,600,L"Segoe UI");
    gFVal=mkf(10,400,L"Segoe UI");
    gFSm =mkf( 9,400,L"Segoe UI");

    // Load icons from embedded resources, with high-visibility dynamic fallback
    gIcon   = (HICON)LoadImageW(hI, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
    gIconSm = (HICON)LoadImageW(hI, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    if(!gIcon)   gIcon   = make_icon(32);
    if(!gIconSm) gIconSm = make_icon(16);

    WNDCLASSEXW wc={0};
    wc.cbSize=sizeof(wc); wc.lpfnWndProc=WndProc; wc.hInstance=hI;
    wc.lpszClassName=L"SSv5"; wc.hCursor=LoadCursorW(NULL,IDC_ARROW);
    wc.hbrBackground=(HBRUSH)GetStockObject(NULL_BRUSH);
    wc.hIcon=gIcon; wc.hIconSm=gIconSm;
    RegisterClassExW(&wc);

    DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    RECT rc={0,0,WW,WH}; AdjustWindowRectEx(&rc,style,FALSE,WS_EX_APPWINDOW);
    int tw=rc.right-rc.left,th=rc.bottom-rc.top;
    int sx=GetSystemMetrics(SM_CXSCREEN),sy=GetSystemMetrics(SM_CYSCREEN);
    gWnd=CreateWindowExW(WS_EX_APPWINDOW,L"SSv5",L"SmoothScroll",style,
                          (sx-tw)/2,(sy-th)/2,tw,th,NULL,NULL,hI,NULL);

    if(g.startup) reg_save();
    tray_add(TRUE);

    gHook=SetWindowsHookExW(WH_MOUSE_LL,hook_proc,hI,0);
    if(!gHook){
        MessageBoxW(NULL,L"Failed to install mouse hook.",L"SmoothScroll",MB_ICONERROR);
        tray_del();
        DeleteCriticalSection(&gCS);
        CloseHandle(mtx);
        return 1;
    }
    ShowWindow(gWnd,SW_SHOW); UpdateWindow(gWnd);

    MSG msg;
    while(GetMessageW(&msg,NULL,0,0)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    DeleteCriticalSection(&gCS); CloseHandle(mtx);
    return 0;
}
