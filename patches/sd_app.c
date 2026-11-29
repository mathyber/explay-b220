/* SD Apps: GO1V interpreter and GO1N native loader. File I/O, allocation and drawing execute in the PS. */
#include "go1.h"
typedef unsigned int u32;
typedef signed int s32;
typedef unsigned short u16;
typedef unsigned char u8;
#define FN(a,t) ((t)(a))
#define MAGIC 0x53444150u
/* Allocator heap type: large requests with any other value assert and reboot. */
#define APP_HEAP 0x44444444u
#define EXIT_REQUESTED 10
typedef struct {
    u32 magic,code,size,status,loads,pc,r[8],steps,checksum,event,mode,catalog,io_count;
} State;
#define ICON_PIXELS (GO1_ICON_SIZE*GO1_ICON_SIZE)
/* The list is every *.GO1 in E:\APPS\ and in the root of the card, sorted by name. */
#define MAX_APPS 32
#define PATH_CHARS 48  /* UCS-2 path with its terminating zero: E:\APPS\ and a long name */
typedef struct {
    u32 count,selected; u16 paths[MAX_APPS][PATH_CHARS]; u8 name_at[MAX_APPS]; u8 has_icon[MAX_APPS];
    u16 titles[MAX_APPS][GO1_TITLE_MAX+1];  /* UTF-16; titles[n][0]==0: show the file name */
    u16 pixels[MAX_APPS][ICON_PIXELS]; u8 alpha[MAX_APPS][ICON_PIXELS];  /* RGB565 as stored (big-endian RAM) */
} Catalog;
#define CAT ((Catalog *)S->catalog)
_Static_assert(sizeof(State)==80,"Must fit the original 81-byte board");
#define S ((volatile State *)0x04388f50u)
typedef u32 (*Handler)(u32,u32,u32);
typedef u32 (*WindowRect)(u32,u32,u32,u32,u32);
typedef u32 (*Open)(const u16 *,u32,u32,u32);
typedef u32 (*Size)(u32,u32 *);
typedef u32 (*Read)(u32,void *,u32,u32 *,u32);
typedef u32 (*Close)(u32);
typedef void *(*Alloc)(u32,u32,const char *,u32);
typedef void (*Free)(void *);
typedef void (*Fill)(u32 *,u32,u32,u32);
typedef u32 (*Text)(u32 *,u32,u32,const u16 *,u32,u32,u32,u32,u32,u32);
typedef u32 (*Label)(u32,const void *,u32);
typedef u32 (*Create)(u32,u32);
typedef u32 (*Invalidate)(u32 *,u32,u32);

/* First payload section: replace only the Games menu's launch callback. */
__attribute__((used,section(".launch")))
u32 launch_sd_apps(void) { return FN(0x4d7da3,Create)(0x70d150,0)&255; }

/* Dynamic App Heap is a ThreadX byte pool. A request that does not fit makes
   the firmware allocator assert and reboot instead of returning 0, so every
   allocation first walks the pool for the largest free block (marker 0xFFFFEEEE). */
#define APP_POOL ((volatile u32 *)0x042c4d50u)
/* Static Byte Heap (allocator type 0x22222222): 530 KB, about 220 KB free with
   the SD Apps window open; its control block comes before Dynamic Base and
   Dynamic App (0x48 each). */
#define STATIC_POOL ((volatile u32 *)0x042c4cc0u)
#define STATIC_HEAP 0x22222222u
#define STATIC_KEEP (64*1024)  /* left to the firmware in that heap */
#define POOL_MARGIN 128
static u32 pool_largest(volatile u32 *pool) {
    if (pool[0]!=0x42595445u) return 0;
    u32 start=pool[6],end=start+pool[7],block=start,best=0;
    for (u32 n=0;n<4096 && block>=start && block+8<=end;n++) {
        u32 next=*(volatile u32 *)block,mark=*(volatile u32 *)(block+4);
        if (next<=block || next>end) break;
        if (mark==0xffffeeeeu && next-block-8>best) best=next-block-8;
        block=next;
    }
    return best;
}
static u32 largest_free(void) { return pool_largest(APP_POOL); }
static void *heap_alloc(u32 size,const char *tag) {
    if (!size || size>0x01000000u || largest_free()<size+POOL_MARGIN) return 0;
    return FN(0x6a5439,Alloc)(size,APP_HEAP,tag,0);
}
static u32 be16(const u8 *p) { return ((u32)p[0]<<8)|p[1]; }
static u32 be32(const u8 *p) { return (be16(p)<<16)|be16(p+2); }
static u32 point(u32 x,u32 y) { return (x<<16)|y; }
static void clear_panel(void) {
    u32 dev[2]={0,0};
    FN(0x4c65ad,Fill)(dev,0,point(175,195),0);
}
static void fill(u32 x,u32 y,u32 w,u32 h,u32 color) {
    if (x>=176 || y>=176 || !w || !h) return;
    if (w>176-x) w=176-x;
    if (h>176-y) h=176-y;
    u32 dev[2]={0,0};
    FN(0x4c65ad,Fill)(dev,point(x,y),point(x+w-1,y+h-1),color&65535);
}
static void text(u32 y,const char *ascii,u32 color) {
    if (y>156) return;
    u16 buffer[65]; u32 count=0,dev[2]={0,0};
    while (count<64 && ascii[count]) { buffer[count]=(u8)ascii[count]; count++; }
    buffer[count]=0;
    FN(0x4cf433,Text)(dev,point(0,y),point(175,y+19),buffer,count,0,color&65535,6,8,0);
}
/* Native mode keeps its window and timer in the unused GO1V registers. */
#define NATIVE_TIMER S->r[6]
#define NATIVE_WINDOW S->r[7]
#define NATIVE_PERIODIC S->r[5]
#define MSG_TIMER 0xf020u  /* parameter points to the expired timer id byte */
typedef u32 (*CreateTimer)(u32,u32,u32);
typedef u32 (*StopTimer)(u32);
static void stop_timer(void) {
    if (S->mode==2 && NATIVE_TIMER) { FN(0x1f5641,StopTimer)(NATIVE_TIMER); NATIVE_TIMER=0; }
}
/* The program may have drawn over the soft key bar: ask MMK for a full
   repaint of the window stack (PostUpdateScreenMsg, 2 = full). */
typedef u32 (*PostUpdate)(u32);
static void repaint_all(void) { FN(0x4d67d3,PostUpdate)(2); }
static const Go1Api api;
static void bt_app_closed(void);  /* bt_net.c */
static void release(void) {
    stop_timer();
    /* A native program frees its own allocations on GO1_CLOSE. */
    if (S->magic==MAGIC && S->code && S->mode==2 && S->pc) {
        u32 entry=S->pc;
        S->pc=0;
        FN(entry,Go1Entry)(&api,GO1_CLOSE,0);
    }
    if (S->magic==MAGIC && S->code) {
        FN(0x6a5469,Free)((void *)S->code);
        S->code=0;
    }
    bt_app_closed();
}
static void release_all(void) {
    release();
    if (S->magic==MAGIC && S->catalog) {
        FN(0x6a5469,Free)((void *)S->catalog);
        S->catalog=0;
    }
}
static void error(u32 status) {
    S->status=status;
    clear_panel();
    text(24,"SD APP ERROR",0xf800);
    char number[]={'0'+(char)status,0};
    text(50,number,0xffff);
    if (S->catalog && CAT->count) {
        const u16 *name=CAT->paths[CAT->selected]+CAT->name_at[CAT->selected];
        u32 count=0,dev[2]={0,0};
        while (count<64 && name[count]) count++;
        FN(0x4cf433,Text)(dev,point(0,90),point(175,109),name,count,0,0xffe0,6,8,0);
    } else text(90,"SD CARD",0xffe0);
    text(120,"F1: RELOAD",0xffff);
}
static int validate(const u8 *p,u32 size) {
    if (size<16 || size>4096 || be32(p)!=0x474f3156 || be16(p+4)!=1 || be16(p+6)!=16 || be16(p+10)) return 0;
    u32 count=be16(p+8),data=16+count*8;
    if (!count || count>256 || data>size || be32(p+12)!=size-data) return 0;
    for (u32 n=0;n<count;n++) {
        const u8 *i=p+16+n*8; u32 op=i[0],a=i[1],b=i[2],c=i[3],v=be32(i+4);
        if (op>13 || a>7 || b>7 || c) return 0;
        if ((op==4 || op==5 || op==6 || op==7 || op==12) && v>=count) return 0;
        if (op==9 && a>3) return 0;
        if (op==10) {
            if (v>=size-data) return 0;
            u32 end=data+v,nchars=0;
            while (end<size && p[end] && nchars<64) {
                if (p[end]<32 || p[end]>126) return 0;
                end++; nchars++;
            }
            if (end>=size || p[end]) return 0;
        }
    }
    return 1;
}
static u32 open_path(const u16 *path) { return FN(0x5edc5f,Open)(path,0x31,0,0); }
static u8 *read_file(const u16 *path,u32 minimum,u32 maximum,u32 *length,u32 *reason) {
    u32 handle=open_path(path);
    if (!handle) { *reason=1; return 0; }
    u32 size=0,actual=0;
    u32 result=FN(0x5ee59f,Size)(handle,&size);
    *length=size;
    if (result || size<minimum || size>maximum) {
        FN(0x5ee485,Close)(handle); *reason=2; return 0;
    }
    u8 *buffer=heap_alloc(size,"GO1V");
    if (!buffer) { FN(0x5ee485,Close)(handle); *reason=3; return 0; }
    result=FN(0x5ee49f,Read)(handle,buffer,size,&actual,0);
    S->io_count=actual;
    u32 closed=FN(0x5ee485,Close)(handle);
    if (result || actual!=size || closed) {
        FN(0x6a5469,Free)(buffer); *reason=4; return 0;
    }
    return buffer;
}
/* Application titles and icons (go1.h), read once per refresh with seek;
   the program itself stays on the card. */
#define LIST_ICON_X 6
#define LIST_TEXT_X 28
#define TEXT_LEFT 3   /* alignment argument of the text call 0x4cf433 (8 centres) */
#define SCREEN_BUFFER ((u16 *)0x04280200u)
typedef u32 (*SeekFile)(u32,u32,u32,u32);
typedef u32 (*InvalidateRect)(u32 *,u32,u32);
static void text_wide_at(u32 x,u32 y,const u16 *wide,u32 count,u32 color,u32 align) {
    if (y>156 || x>=176) return;
    u32 dev[2]={0,0};
    FN(0x4cf433,Text)(dev,point(x,y),point(175,y+19),wide,count,0,color&65535,6,align,0);
}
static u32 read_exact(u32 handle,void *buffer,u32 size) {
    u32 actual=0;
    return !FN(0x5ee49f,Read)(handle,buffer,size,&actual,0) && actual==size;
}
static u32 seek_to(u32 handle,u32 at) { return !FN(0x5ee527,SeekFile)(handle,0,at,0); }
static void load_extras(Catalog *catalog,u32 n) {
    catalog->has_icon[n]=0; catalog->titles[n][0]=0;
    u32 handle=open_path(catalog->paths[n]);
    if (!handle) return;
    u8 head[32]; u32 size=0;
    if (!FN(0x5ee59f,Size)(handle,&size) && read_exact(handle,head,32) && be32(head)==GO1_MAGIC) {
        u32 at=be32(head+28);
        u8 two[2];
        if (at>=32 && at+2<=size && seek_to(handle,at) && read_exact(handle,two,2)) {
            u32 count=be16(two);
            u16 *title=catalog->titles[n];
            if (count && count<=GO1_TITLE_MAX && at+2+count*2<=size && read_exact(handle,title,count*2))
                title[count]=0;
            else title[0]=0;
        }
        at=be32(head+24);
        u8 dims[4];
        if (at>=32 && at<size && size-at==GO1_ICON_BYTES && seek_to(handle,at) &&
            read_exact(handle,dims,4) && be16(dims)==GO1_ICON_SIZE && be16(dims+2)==GO1_ICON_SIZE &&
            read_exact(handle,catalog->pixels[n],ICON_PIXELS*2) && read_exact(handle,catalog->alpha[n],ICON_PIXELS))
            catalog->has_icon[n]=1;
    }
    FN(0x5ee485,Close)(handle);
}
static u32 blend(u32 back,u32 front,u32 a) {
    u32 r=(((front>>11)&31)*a+((back>>11)&31)*(255-a))/255;
    u32 g=(((front>>5)&63)*a+((back>>5)&63)*(255-a))/255;
    u32 b=((front&31)*a+(back&31)*(255-a))/255;
    return (r<<11)|(g<<5)|b;
}
static void draw_icon(u32 x,u32 y,const u16 *pixels,const u8 *alpha) {
    for (u32 row=0;row<GO1_ICON_SIZE;row++)
        for (u32 col=0;col<GO1_ICON_SIZE;col++) {
            u32 i=row*GO1_ICON_SIZE+col,a=alpha[i];
            if (!a) continue;
            u16 *target=SCREEN_BUFFER+(y+row)*176+x+col;
            *target=(u16)(a==255?pixels[i]:blend(*target,pixels[i],a));
        }
    u32 dev[2]={0,0};
    FN(0x1d081f,InvalidateRect)(dev,point(x,y),point(x+GO1_ICON_SIZE-1,y+GO1_ICON_SIZE-1));
}
static void menu(void) {
    static const u16 header[]={0x041f,0x0440,0x0438,0x043b,0x043e,0x0436,0x0435,0x043d,0x0438,0x044f};  /* Приложения */
    clear_panel(); text_wide_at(0,4,header,sizeof(header)/2,0xffff,8);
    if (!S->catalog || !CAT->count) {
        text(54,"NO APPLICATIONS",0xffe0);
        text(84,"E:\\APPS\\*.GO1",0xffff);
        return;
    }
    u32 first=0;
    while (CAT->selected>=first+6) first+=6;
    /* More than one page: "page/pages" at the right of the header and a
       scroll bar along the right edge, its thumb on the current page. */
    u32 pages=(CAT->count+5)/6,page=first/6,width=176;
    if (pages>1) {
        u16 label[8]; u32 k=0;
        if (page+1>=10) label[k++]=(u16)('0'+(page+1)/10);
        label[k++]=(u16)('0'+(page+1)%10); label[k++]='/';
        if (pages>=10) label[k++]=(u16)('0'+pages/10);
        label[k++]=(u16)('0'+pages%10);
        text_wide_at(176-4-k*7,4,label,k,0xbdf7,TEXT_LEFT);
        u32 top=32,height=140,thumb=height/pages;
        fill(172,top,3,height,0x2104);
        fill(172,top+page*height/pages,3,page+1==pages?height-page*height/pages:thumb,0x07ff);
        width=170;
    }
    for (u32 i=0;i<6 && first+i<CAT->count;i++) {
        u32 n=first+i,selected=n==CAT->selected,y=32+i*24;
        if (selected) fill(0,y,width,20,0x2104);
        u32 color=selected?0x07ff:0xffff,length=0;
        while (length<GO1_TITLE_MAX && CAT->titles[n][length]) length++;
        /* Capitals take rows +3..+11 of the text box: +2 centres them in the 20-row bar. */
        if (length) text_wide_at(LIST_TEXT_X,y+2,CAT->titles[n],length,color,TEXT_LEFT);
        else {
            const u16 *name=CAT->paths[n]+CAT->name_at[n];
            while (length<PATH_CHARS && name[length]) length++;
            text_wide_at(LIST_TEXT_X,y+2,name,length,color,TEXT_LEFT);
        }
        if (CAT->has_icon[n]) draw_icon(LIST_ICON_X,y+2,CAT->pixels[n],CAT->alpha[n]);
    }
}
/* SFS_FindFirstFile(pattern, data) returns the search handle, 0 when nothing
   matches; SFS_FindNextFile(handle, data) returns 0 on a match. The firmware
   find data is 556 bytes: attributes u16 at 0x14, size at 0x18, long name at 0x1c. */
typedef u32 (*FindFirst)(const u16 *,u8 *);
typedef u32 (*FindNext)(u32,u8 *);
typedef u32 (*FindClose)(u32);
static u32 lower(u32 c) { return c>='A' && c<='Z'?c+32:c; }
static int before(const u16 *a,const u16 *b) {
    for (;;a++,b++) {
        u32 x=lower(*a),y=lower(*b);
        if (x!=y || !x) return x<y;
    }
}
/* Inserts folder+name in name order; titles and icons are read afterwards. */
static void add_program(Catalog *catalog,const u16 *folder,const u16 *name) {
    u32 f=0,l=0;
    while (folder[f]) f++;
    while (name[l]) l++;
    if (!l || f+l>=PATH_CHARS || catalog->count>=MAX_APPS) return;
    u32 at=catalog->count;
    while (at && before(name,catalog->paths[at-1]+catalog->name_at[at-1])) {
        for (u32 i=0;i<PATH_CHARS;i++) catalog->paths[at][i]=catalog->paths[at-1][i];
        catalog->name_at[at]=catalog->name_at[at-1];
        at--;
    }
    for (u32 i=0;i<f;i++) catalog->paths[at][i]=folder[i];
    for (u32 i=0;i<=l;i++) catalog->paths[at][f+i]=name[i];
    catalog->name_at[at]=(u8)f;
    catalog->count++;
}
static void scan_folder(Catalog *catalog,const u16 *folder) {
    static const u16 mask[]={'*','.','G','O','1',0};
    u16 pattern[16]; u32 n=0;
    while (folder[n]) { pattern[n]=folder[n]; n++; }
    for (u32 i=0;i<6;i++) pattern[n+i]=mask[i];
    u32 data[556/4];
    u32 search=FN(0x5ee5c1,FindFirst)(pattern,(u8 *)data);
    if (!search) return;
    do {
        if (!(*(const u16 *)((const u8 *)data+0x14)&0x10))  /* not a folder */
            add_program(catalog,folder,(const u16 *)((const u8 *)data+0x1c));
    } while (!FN(0x5ee8bb,FindNext)(search,(u8 *)data));
    FN(0x5ee94b,FindClose)(search);
}
static void refresh(void) {
    static const u16 apps[]={'E',':','\\','A','P','P','S','\\',0},root[]={'E',':','\\',0};
    release_all(); S->mode=0; S->status=0;
    Catalog *catalog=heap_alloc(sizeof(Catalog),"GO1V catalog");
    if (!catalog) { S->status=3; menu(); return; }
    catalog->count=0; catalog->selected=0; S->catalog=(u32)catalog;
    scan_folder(catalog,apps);
    scan_folder(catalog,root);
    for (u32 n=0;n<catalog->count;n++) load_extras(catalog,n);
    menu();
}
static void *api_alloc(u32 size) { return heap_alloc(size,"GO1N"); }
/* A large buffer from the Static Byte Heap, keeping STATIC_KEEP for the firmware;
   0 if it does not fit (checked first: the allocator reboots on failure). */
static void *api_alloc_static(u32 size) {
    if (!size || size>0x01000000u || pool_largest(STATIC_POOL)<size+STATIC_KEEP) return 0;
    return FN(0x6a5439,Alloc)(size,STATIC_HEAP,"GO1S",0);
}
static u32 api_heap_free(void) { u32 free=largest_free(); return free>POOL_MARGIN?free-POOL_MARGIN:0; }
static void api_free(void *block) { if (block) FN(0x6a5469,Free)(block); }
static u32 api_open(const char *ascii) {
    u16 path[64]; u32 i=0;
    while (i<63 && ascii[i]) { path[i]=(u8)ascii[i]; i++; }
    path[i]=0;
    return FN(0x5edc5f,Open)(path,0x31,0,0);
}
static u32 api_size(u32 handle) {
    u32 size=0;
    return FN(0x5ee59f,Size)(handle,&size)?0xffffffffu:size;
}
static u32 api_read(u32 handle,void *buffer,u32 size) {
    u32 actual=0;
    return FN(0x5ee49f,Read)(handle,buffer,size,&actual,0)?0xffffffffu:actual;
}
static void api_close(u32 handle) { FN(0x5ee485,Close)(handle); }
static void api_text(u32 y,const char *ascii,u32 color) { text(y,ascii,color); }
static void api_exit(void) { S->status=EXIT_REQUESTED; }
/* One window timer per program: MMK_CreateWinTimer(window, ms, periodic). */
static u32 api_timer(u32 ms,u32 periodic) {
    stop_timer();
    if (!ms) return 0;
    NATIVE_PERIODIC=periodic?1:0;
    NATIVE_TIMER=FN(0x1f55ef,CreateTimer)(NATIVE_WINDOW,ms,NATIVE_PERIODIC)&255;
    return NATIVE_TIMER;
}
/* Main LCD layer buffer (ROM literal at 0x3aa01c) and the GUI call that merges
   a rectangle into the pending LCD update; both are used by the stock fill. */
#define SCREEN ((unsigned short *)0x04280200u)
static unsigned short *api_screen(void) { return SCREEN; }
static void api_flush(u32 x,u32 y,u32 w,u32 h) {
    if (x>=GO1_SCREEN_WIDTH || y>=GO1_SCREEN_HEIGHT || !w || !h) return;
    if (w>GO1_SCREEN_WIDTH-x) w=GO1_SCREEN_WIDTH-x;
    if (h>GO1_SCREEN_HEIGHT-y) h=GO1_SCREEN_HEIGHT-y;
    u32 dev[2]={0,0};
    FN(0x1d081f,Invalidate)(dev,point(x,y),point(x+w-1,y+h-1));
}
/* RAM word incremented by the 1 ms system tick (measured against virtual time). */
/* The firmware millisecond counter (PS 0x484f88 double-reads it until stable;
   the delay loop 0x48a9ec waits on it). Not the word 0x042ccec0: that is only
   the time saved when the idle task goes to sleep, so it stands still while a
   program keeps the CPU busy. */
#define MS_COUNTER (*(volatile u32 *)0x81003004u)
static u32 api_ms(void) {
    u32 a, b;
    do { a = MS_COUNTER; b = MS_COUNTER; } while (a != b);
    return a;
}
/* SFS_SetFilePointer(handle, 64-bit offset in r1:r2 (ADS order: high, low), origin 0 = begin). */
typedef u32 (*Seek)(u32,u32,u32,u32);
static u32 api_seek(u32 handle,u32 offset) { return FN(0x5ee527,Seek)(handle,0,offset,0); }
static u32 api_open_wide(const u16 *path) { return FN(0x5edc5f,Open)(path,0x31,0,0); }
static void api_text_wide(u32 y,const u16 *wide,u32 color) {
    if (y>156) return;
    u32 count=0,dev[2]={0,0};
    while (count<64 && wide[count]) count++;
    FN(0x4cf433,Text)(dev,point(0,y),point(175,y+19),wide,count,0,color&65535,6,8,0);
}
static void found(const u8 *data,Go1FindEntry *entry) {
    entry->attributes=*(const u16 *)(data+0x14);
    entry->size=*(const u32 *)(data+0x18);
    const u16 *name=(const u16 *)(data+0x1c);
    u32 i=0;
    for (;i<GO1_NAME_MAX && name[i];i++) entry->name[i]=name[i];
    entry->name[i]=0;
}
static u32 api_find_first(const u16 *pattern,Go1FindEntry *entry) {
    u32 data[556/4];
    u32 search=FN(0x5ee5c1,FindFirst)(pattern,(u8 *)data);
    if (search) found((u8 *)data,entry);
    return search;
}
static u32 api_find_next(u32 search,Go1FindEntry *entry) {
    u32 data[556/4];
    u32 error=FN(0x5ee8bb,FindNext)(search,(u8 *)data);
    if (!error) found((u8 *)data,entry);
    return error;
}
static void api_find_close(u32 search) { FN(0x5ee94b,FindClose)(search); }
static void api_text_at(u32 x,u32 y,const u16 *wide,u32 color) {
    u32 count=0;
    while (count<64 && wide[count]) count++;
    text_wide_at(x,y,wide,count,color,TEXT_LEFT);
}
/* ---------- packet data and TCP (firmware socket layer, as the stock browser) ----------
   MMIBRW_AcitvieGPRS 0x5991e6 activates PDP with the browser's access point profile;
   its state s_wap_context.gprs_state (0x436e868+0x48): 3 activating, 1 active.
   Socket calls 0x2cfb32 socket(2,1,0,net 1), 0x2cfb92 mode 0x1014 (nonblocking, as CMS),
   0x2cfb6e connect, 0x2cfbca send, 0x2cfbaa recv, 0x2cfc2c close, 0x2cfc38 last error
   (6 would block, 13 closed), 0x2cf9c6 host lookup (hostent, 0 while pending). */
#define GPRS_STATE (*(volatile u32 *)(0x0436e868u+0x48))
typedef void (*Void)(void);
typedef u32 (*Call1)(u32);
typedef u32 (*Call3)(u32,u32,u32);
typedef u32 (*Call4)(u32,u32,u32,u32);
static u32 api_net_state(void) {
    u32 state=GPRS_STATE;
    return state==1?GO1_NET_READY:state==3?GO1_NET_CONNECTING:GO1_NET_OFF;
}
static u32 api_net_start(void) {
    u32 state=GPRS_STATE;
    if (state!=1 && state!=3) FN(0x5991e7,Void)();
    return api_net_state();
}
static u32 api_dns(const char *host) {
    const u32 *entry=(const u32 *)FN(0x2cf9c7,Call1)((u32)host);
    if (!entry || entry[3]!=4 || !entry[4]) return 0;
    const u32 *list=(const u32 *)entry[4];
    return list[0]?*(const u32 *)list[0]:0;
}
static u32 socket_error(u32 handle) { return FN(0x2cfc39,Call1)(handle); }
static u32 api_tcp_open(void) {
    u32 handle=FN(0x2cfb33,Call4)(2,1,0,1);
    if (handle==0xffffffffu || !handle) return 0;
    FN(0x2cfb93,Call3)(handle,0x1014,0);
    return handle;
}
static u32 api_tcp_connect(u32 handle,u32 ipv4,u32 port) {
    u8 address[16]={0,2,(u8)(port>>8),(u8)port,(u8)(ipv4>>24),(u8)(ipv4>>16),(u8)(ipv4>>8),(u8)ipv4};
    if (!FN(0x2cfb6f,Call3)(handle,(u32)address,16)) return 0;
    u32 error=socket_error(handle);
    return error==6 || error==22 || error==36 || error==37 || error==115 || error==119?GO1_AGAIN:GO1_ERROR;
}
static u32 transfer(u32 function,u32 handle,u32 data,u32 length) {
    u32 count=FN(function,Call4)(handle,data,length,0);
    if (count!=0xffffffffu) return count;
    u32 error=socket_error(handle);
    return error==6?GO1_AGAIN:error==13?0:GO1_ERROR;
}
static u32 api_tcp_send(u32 handle,const void *data,u32 length) { return transfer(0x2cfbcb,handle,(u32)data,length); }
static u32 api_tcp_recv(u32 handle,void *buffer,u32 length) { return transfer(0x2cfbab,handle,(u32)buffer,length); }
static void api_tcp_close(u32 handle) { FN(0x2cfc2d,Call1)(handle); }
/* RTC counters (as RTC_GetTime 0x18e6cc reads them, without its wait for pending
   shadow writes, which sleeps in 20 ms steps): +0 second, +4 minute, +8 hour,
   +0xc day since 1980. Read twice so a carry between the reads is not mixed in. */
#define RTC ((volatile u32 *)0x89000000u)
static u32 api_clock(void) {
    for (u32 attempt=0;attempt<3;attempt++) {
        u32 s=RTC[0]&63,m=RTC[1]&63,h=RTC[2]&31,d=RTC[3]&0xffff;
        if (s==(RTC[0]&63) && m==(RTC[1]&63) && h==(RTC[2]&31) && d==(RTC[3]&0xffff))
            return s>59 || m>59 || h>23?0:d*86400u+h*3600u+m*60u+s;
    }
    return 0;
}
/* ---------- writing files: SFS_CreateFile 0x5edc5e modes as the PS uses them:
   read 1, write 2, then 0x10 create new, 0x20 create always, 0x30 open existing,
   0x50 append. SFS_WriteFile 0x5ee4d0 (handle, data, size, &written, 0),
   SFS_DeleteFile 0x5edf3c (path, 0), SFS_CreateDirectory 0x5ede70 (path),
   SFS_RenameFile 0x5ee04a (from, to, 0); 0 is success. ---------- */
typedef u32 (*WriteFile)(u32,const void *,u32,u32 *,u32);
typedef u32 (*Path2)(const u16 *,u32);
typedef u32 (*Path1)(const u16 *);
typedef u32 (*Rename)(const u16 *,const u16 *,u32);
static u32 api_create(const u16 *path) { return FN(0x5edc5f,Open)(path,0x22,0,0); }
static u32 api_open_update(const u16 *path) { return FN(0x5edc5f,Open)(path,0x33,0,0); }
static u32 api_open_append(const u16 *path) { return FN(0x5edc5f,Open)(path,0x52,0,0); }
static u32 api_write(u32 handle,const void *data,u32 size) {
    u32 written=0;
    return FN(0x5ee4d1,WriteFile)(handle,data,size,&written,0)?GO1_ERROR:written;
}
static u32 api_remove(const u16 *path) { return FN(0x5edf3d,Path2)(path,0); }
static u32 api_make_dir(const u16 *path) { return FN(0x5ede71,Path1)(path); }
static u32 api_rename(const u16 *from,const u16 *to) { return FN(0x5ee04b,Rename)(from,to,0); }
#include "bt_net.c"  /* internet over Bluetooth and its Settings -> Bluetooth item */
static const Go1Api api={GO1_API_VERSION,sizeof(Go1Api),api_alloc,api_free,api_open,api_size,api_read,
                         api_close,fill,api_text,api_exit,api_heap_free,api_screen,api_flush,
                         api_timer,api_ms,api_seek,api_open_wide,api_text_wide,
                         api_find_first,api_find_next,api_find_close,api_text_at,
                         go_net_start,go_net_state,go_dns,go_tcp_open,go_tcp_connect,
                         go_tcp_send,go_tcp_recv,go_tcp_close,api_clock,
                         api_create,api_open_update,api_open_append,api_write,api_remove,api_make_dir,api_rename,
                         api_alloc_static};
/* Relocate a GO1N file in place: the image starts after the 32-byte header,
   .bss follows the image and may overwrite the already applied table.
   Takes ownership of the file buffer and frees it on failure. */
static u8 *reject(u8 *file) { FN(0x6a5469,Free)(file); return 0; }
static u8 *prepare_native(u8 *file,u32 size) {
    if (size<32 || be16(file+4)!=GO1_VERSION || be16(file+6)!=32) return reject(file);
    u32 length=be32(file+8),bss=be32(file+12),entry=be32(file+16),count=be32(file+20);
    u32 icon=be32(file+24),title=be32(file+28);
    if (!length || length>GO1_MAX_FILE || bss>GO1_MAX_FILE || !(entry&1) || (entry&~1u)>=length ||
        count>(GO1_MAX_FILE>>2)) return reject(file);
    /* After the relocations: optional title, then optional icon, then the end. */
    u32 end=32+length+count*4;
    if (title) {
        if (title!=end || end+2>size) return reject(file);
        u32 chars=be16(file+end);
        if (!chars || chars>GO1_TITLE_MAX) return reject(file);
        end+=2+chars*2;
    }
    if (icon) {
        if (icon!=end) return reject(file);
        end+=GO1_ICON_BYTES;
    }
    if (size!=end) return reject(file);
    u32 need=32+length+bss;
    if (need>size) {
        u8 *bigger=heap_alloc(need,"GO1N");
        if (!bigger) return reject(file);
        for (u32 i=0;i<size;i++) bigger[i]=file[i];
        FN(0x6a5469,Free)(file); file=bigger;
    }
    u8 *image=file+32; const u8 *table=image+length;
    for (u32 i=0;i<count;i++) {
        u32 at=be32(table+i*4);
        if (at&3 || at+4>length) return reject(file);
    }
    for (u32 i=0;i<count;i++) {
        u32 *word=(u32 *)(image+be32(table+i*4));
        *word+=(u32)image;
    }
    for (u32 i=0;i<bss;i++) image[length+i]=0;
    S->pc=(u32)image+entry;
    return file;
}
static int load(void) {
    release(); S->mode=1; S->loads++; S->pc=0; S->steps=0; S->status=0;
    S->checksum=0; S->size=0; S->io_count=0;
    for (u32 i=0;i<8;i++) S->r[i]=0;
    clear_panel();
    u32 size=0,reason=0;
    u8 *buffer=read_file(CAT->paths[CAT->selected],16,GO1_MAX_FILE,&size,&reason);
    S->size=size;
    if (!buffer) { error(reason); return 0; }
    u32 sum=2166136261u;
    for (u32 i=0;i<size;i++) sum=(sum^buffer[i])*16777619u;
    if (be32(buffer)==GO1_MAGIC) {
        u8 *ready=prepare_native(buffer,size);
        if (!ready) { S->pc=0; error(5); return 0; }
        buffer=ready; S->mode=2;
    } else if (!validate(buffer,size)) {
        FN(0x6a5469,Free)(buffer); error(5); return 0;
    }
    S->code=(u32)buffer;
    S->checksum=sum; S->status=0;
    return 1;
}
/* The red key (press or release) ends any program and returns to the list,
   unless a native program answers GO1_KEEP: the JVM does, to give a MIDlet
   destroyApp first, and ends by itself. */
static void red_key(u32 win,u32 message) {
    if (S->mode==2 && S->code && !S->status) {
        S->event=message; S->steps++; NATIVE_WINDOW=win;
        u32 answer=FN(S->pc,Go1Entry)(&api,message,0);
        if (answer==GO1_KEEP && S->status!=EXIT_REQUESTED) return;
    }
    u32 native=S->mode==2;
    release(); S->mode=0; S->status=0; menu();
    if (native) repaint_all();
}
static void run(u32 win,u32 event,u32 param) {
    if (!S->code || S->status) return;
    if (S->mode==2) {
        S->event=event; S->steps++; NATIVE_WINDOW=win;
        FN(S->pc,Go1Entry)(&api,event,param);
        if (S->status==EXIT_REQUESTED) { release(); S->mode=0; S->status=0; menu(); repaint_all(); }
        return;
    }
    const u8 *p=(const u8 *)S->code;
    u32 count=be16(p+8),data=16+count*8;
    S->event=event;
    for (u32 budget=0;budget<512;budget++) {
        if (S->pc>=count) { error(6); return; }
        const u8 *i=p+16+S->pc*8;
        u32 op=i[0],a=i[1],b=i[2],v=be32(i+4);
        S->pc++; S->steps++;
        switch (op) {
        case 0: S->status=9; return;
        case 1: S->r[a]=v; break;
        case 2: S->r[a]+=v; break;
        case 3: S->r[a]=S->r[b]; break;
        case 4: S->pc=v; break;
        case 5: if (S->r[a]==S->r[b]) S->pc=v; break;
        case 6: if (S->r[a]!=S->r[b]) S->pc=v; break;
        case 7: if ((s32)S->r[a]<(s32)S->r[b]) S->pc=v; break;
        case 8: fill(0,0,176,176,v); break;
        case 9: fill(S->r[a],S->r[a+1],S->r[a+2],S->r[a+3],S->r[a+4]); break;
        case 10: text(S->r[a],(const char *)p+data+v,S->r[b]); break;
        case 11: S->r[a]=event; break;
        case 12: S->pc=v; return;
        case 13: S->pc=0; break;
        default: error(7); return;
        }
    }
    error(8);
}
__attribute__((used,section(".entry")))
u32 game_handler(u32 win,u32 msg,u32 param) {
    Handler original=FN(0x60f74f,Handler);
    if (msg==0xf021) {
        /* Only the window part of Sokoban's open (0x60f7f2): its game set-up
           (0x60f246) clears its RAM up to 0x0438918c, where the loader keeps
           the Bluetooth settings and BtNet pointer (bt_net.c) -- programs
           then lost the network at random. */
        release_all();
        FN(0x4a14c7,BtF1)(0);
        FN(0x4cc4a1,WindowRect)(win,0x40000000u,0x40000000u,0x40000014u,0);
        volatile u32 *state=(volatile u32 *)S;
        for (u32 i=0;i<sizeof(State)/4;i++) state[i]=0;
        S->magic=MAGIC;
        static const u16 empty[]={0};
        struct {const u16 *s;u16 length,padding;} label={empty,0,0};
        FN(0x4c5b69,Label)(0x16000c,&label,0);
        refresh();
        return 1;
    }
    if (msg==0xf022) { release_all(); return original(win,msg,param); }
    if (S->magic==MAGIC && S->mode==0) {
        if (msg==0xfa16) { refresh(); return 1; }
        if (S->catalog && CAT->count) {
            if (msg==0xfa01) { if (CAT->selected) CAT->selected--; menu(); return 1; }
            if (msg==0xfa02) { if (CAT->selected+1<CAT->count) CAT->selected++; menu(); return 1; }
            if (msg==0xfa1b) { if (load()) run(win,0xf021,0); return 1; }
        }
        if (msg==0xf024 || msg==0xf025 || msg==0x40000014) { menu(); return 1; }
        if ((msg>=0xfa00 && msg<0xfa17) || msg==0xfa1b || msg==0xf001) return 1;
        if (msg==0xfb18) return 1;  /* release of the red key that just ended a program */
        return original(win,msg,param);
    }
    if (msg==0xfa18 || msg==0xfb18) { red_key(win,msg); return 1; }
    if (S->mode==2 && !S->status) {
        /* Native programs get every key, soft keys included; a long press
           of the right soft key is the loader's way back to the list. */
        if (msg==0xfc17) { release(); S->mode=0; menu(); repaint_all(); return 1; }
        if (msg>=0xfa00 && msg<0xff00) { run(win,msg,0); return 1; }
    }
    if (msg==0xfa17) { u32 native=S->mode==2; release(); S->mode=0; S->status=0; menu(); if (native) repaint_all(); return 1; }
    if (msg==0xfa16) { if (load()) run(win,0xf021,0); return 1; }
    if (msg==0xf024 || msg==0xf025 || msg==0x40000014 || (msg>=0xfa00 && msg<0xfa17) || msg==0xfa1b) {
        if (S->status && S->status<9) error(S->status);
        else run(win,msg,0);
        return 1;
    }
    if (msg==MSG_TIMER && S->mode==2 && NATIVE_TIMER && param && *(const u8 *)param==NATIVE_TIMER) {
        u32 id=NATIVE_TIMER;
        if (!NATIVE_PERIODIC) NATIVE_TIMER=0;  /* the firmware already deleted a one-shot timer */
        run(win,msg,id);
        return 1;
    }
    if (msg==0xf001) return 1;
    return original(win,msg,param);
}
