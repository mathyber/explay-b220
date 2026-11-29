/* Native GO1 text editor. No libc and no firmware-private addresses.
   go1-title: Текстовый редактор */
#include "go1.h"
typedef go1_u32 u32;
typedef unsigned short u16;
typedef unsigned char u8;
#define CAP 32768
#define RAW_CAP (CAP*4+4)
#define PATH_CAP 256
#define FILES 96
#define BG 0xef5b
#define FG 0x1082
#define BLUE 0x19ca
#define MUTED 0x632c
#define WHITE 0xffff
extern const unsigned char editor_font_10[], editor_font_12[], editor_font_14[];
static const u8 *const fonts[]={editor_font_10,editor_font_12,editor_font_14};
static const u8 *editor_font=editor_font_12;
static u32 font_index=1,font_choice;
static const u16 settings_path[]={'E',':','\\','G','O','1','E','D','I','T','.','C','F','G',0};
static const Go1Api *api;
static u16 *screen;
static u32 storage[2][CAP], *doc, *undo;
static u8 raw[RAW_CAP];
static u32 len, pos, undo_len, undo_pos, undo_valid, dirty;
static u16 rows[CAP+2];
static u32 row_count, top, layout_dirty;
static u32 clip[2048], clip_len;
static u16 path[PATH_CAP], folder[PATH_CAP], candidate[PATH_CAP];
static u32 field[PATH_CAP], field_len, field_pos;
static u32 query[PATH_CAP], query_len;
static const char *notice;
enum { EDIT, MENU, BROWSE, NAME, FIND, ASK_DIRTY, ASK_OVERWRITE, HELP, FONT_SIZE, READER, DISK_ENCODING };
static u32 reader_active;
static u32 home_view(void) { return reader_active?READER:EDIT; }
static u32 stream_active,stream_job,stream_context_fence,stream_context_run,stream_context_carry;
static u32 encoding_choice;
static int decode_too_large;
static int stream_open(const u16 *name);
static void stream_close(void);
static void stream_tick(void);
static void stream_forward(void);
static void stream_backward(void);
static void stream_home(void);
static void stream_end(void);
static void stream_leave(void);
static u32 stream_percent(void);
static void stream_bar(void);
enum { UTF8, UTF16LE, UTF16BE, CP1251 };
enum { NOTHING, NEW_TXT, NEW_MD, OPEN_FILE, QUIT };
static u32 view, selected, help_page, after_save, confirm_choice;
static u32 encoding, bom, eol, new_markdown; /* 0 LF, 1 CRLF, 2 CR */
static u32 input_mode, tap_key, tap_index, tap_at, tap_time, timer_id;
static int tap_active;
typedef struct { u16 name[PATH_CAP]; u32 directory; } Item;
static Item items[FILES];
static u32 item_count, item_selected, list_truncated;
static const char *const menu[] = {
    "Сохранить", "Сохранить как...", "Открыть...", "Новый TXT", "Новый Markdown",
    "Отмена / повтор", "Найти...", "Найти далее", "Копировать строку", "Вырезать строку",
    "Вставить", "В начало", "В конец", "Страница вверх", "Страница вниз",
    "Кодировка", "Переводы строк", "Размер шрифта", "Справка", "Выход", "Режим чтения"
};
#define MENU_COUNT (sizeof(menu)/sizeof(menu[0]))
static const char *const reader_menu[]={"Редактировать", "Открыть...", "Размер шрифта", "В начало", "В конец", "Справка", "Выход", "Кодировка чтения"};
#define READER_MENU_COUNT (sizeof(reader_menu)/sizeof(reader_menu[0]))
static const u16 cp1251[128] = {
    0x402,0x403,0x201a,0x453,0x201e,0x2026,0x2020,0x2021,0x20ac,0x2030,0x409,0x2039,0x40a,0x40c,0x40b,0x40f,
    0x452,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,0,0x2122,0x459,0x203a,0x45a,0x45c,0x45b,0x45f,
    0xa0,0x40e,0x45e,0x408,0xa4,0x490,0xa6,0xa7,0x401,0xa9,0x404,0xab,0xac,0xad,0xae,0x407,
    0xb0,0xb1,0x406,0x456,0x491,0xb5,0xb6,0xb7,0x451,0x2116,0x454,0xbb,0x458,0x405,0x455,0x457,
    0x410,0x411,0x412,0x413,0x414,0x415,0x416,0x417,0x418,0x419,0x41a,0x41b,0x41c,0x41d,0x41e,0x41f,
    0x420,0x421,0x422,0x423,0x424,0x425,0x426,0x427,0x428,0x429,0x42a,0x42b,0x42c,0x42d,0x42e,0x42f,
    0x430,0x431,0x432,0x433,0x434,0x435,0x436,0x437,0x438,0x439,0x43a,0x43b,0x43c,0x43d,0x43e,0x43f,
    0x440,0x441,0x442,0x443,0x444,0x445,0x446,0x447,0x448,0x449,0x44a,0x44b,0x44c,0x44d,0x44e,0x44f
};

static u32 wide_len(const u16 *s) { u32 n=0; while(s[n]) ++n; return n; }
static void wide_copy(u16 *d,const u16 *s) { while((*d++=*s++)) {} }
static u32 lower(u32 c) {
    if(c>='A' && c<='Z') return c+32;
    if(c>=0x410 && c<=0x42f) return c+32;
    return c==0x401?0x451:c;
}
static int same_path(const u16 *a,const u16 *b) {
    while(*a && lower(*a)==lower(*b)) { ++a; ++b; } return *a==*b;
}
static int utf8_next(const u8 *s,u32 size,u32 *at,u32 *out) {
    u32 c, n, min;
    if(*at>=size) return 0;
    c=s[(*at)++];
    if(c<128) { *out=c; return 1; }
    if(c>=0xc2 && c<=0xdf) { n=1; min=128; c&=31; }
    else if(c>=0xe0 && c<=0xef) { n=2; min=2048; c&=15; }
    else if(c>=0xf0 && c<=0xf4) { n=3; min=65536; c&=7; }
    else return -1;
    while(n--) {
        if(*at>=size || (s[*at]&0xc0)!=0x80) return -1;
        c=(c<<6)|(s[(*at)++]&63);
    }
    if(c<min || c>0x10ffff || (c>=0xd800 && c<=0xdfff)) return -1;
    *out=c; return 1;
}
static u32 from_utf8(u32 *out,const char *s,u32 capacity) {
    u32 size=0,at=0,n=0,c;
    while(s[size]) ++size;
    while(n<capacity && utf8_next((const u8 *)s,size,&at,&c)==1) out[n++]=c;
    return n;
}
static u32 rd16(const u8 *p) { return ((u32)p[0]<<8)|p[1]; }
static u32 rd32(const u8 *p) { return (rd16(p)<<16)|rd16(p+2); }
static const u8 *glyph(u32 c) {
    u32 lo=0,hi=rd16(editor_font+6);
    while(lo<hi) {
        u32 mid=(lo+hi)/2;
        const u8 *g=editor_font+8+mid*8;
        if(rd16(g)==c) return g;
        if(rd16(g)<c) lo=mid+1; else hi=mid;
    }
    return c=='?'?0:glyph('?');
}
static u32 width(u32 c) { const u8 *g=glyph(c=='\t'?' ':c); return g?g[2]*(c=='\t'?4:1):6; }
static u32 line_height(void) { return editor_font[3]+2; }
static u32 visible_rows(void) { return 164/line_height(); }
static void fill(int x,int y,int w,int h,u16 color) {
    int xx,yy;
    if(x<0) { w+=x; x=0; } if(y<0) { h+=y; y=0; }
    if(x+w>176) w=176-x; if(y+h>220) h=220-y;
    for(yy=y; yy<y+h; ++yy) for(xx=x; xx<x+w; ++xx) screen[yy*176+xx]=color;
}
static void character(int x,int y,u32 c,u16 color) {
    const u8 *g=glyph(c);
    const u8 *bits;
    u32 row,col;
    if(!g || c=='\t') return;
    bits=editor_font+8+rd16(editor_font+6)*8+rd32(g+4);
    for(row=0; row<editor_font[3]; ++row) for(col=0; col<g[3]; ++col) {
        int px=x+(int)col,py=y+(int)row;
        u32 index=row*g[3]+col,alpha=(bits[index/2]>>(index%2?0:4))&15;
        if(px>=0 && px<174 && py>=0 && py<220 && alpha) {
            u16 *pixel=screen+py*176+px;
            if(alpha==15) *pixel=color;
            else {
                u32 background=*pixel,inverse=15-alpha;
                u32 r=(((color>>11)&31)*alpha+((background>>11)&31)*inverse+7)/15;
                u32 g6=(((color>>5)&63)*alpha+((background>>5)&63)*inverse+7)/15;
                u32 b=((color&31)*alpha+(background&31)*inverse+7)/15;
                *pixel=(u16)((r<<11)|(g6<<5)|b);
            }
        }
    }
}
static void scrollbar(u32 y,u32 height,u32 total,u32 visible,u32 start) {
    u32 thumb,offset;
    if(total<=visible) return;
    thumb=height*visible/total;
    if(thumb<8) thumb=8;
    offset=start*(height-thumb)/(total-visible);
    fill(174,(int)y,2,(int)height,0xd6b8);
    fill(174,(int)(y+offset),2,(int)thumb,BLUE);
}
static void text(int x,int y,const char *s,u16 color) {
    u32 chars[128],n=from_utf8(chars,s,128),i;
    for(i=0;i<n && x+(int)width(chars[i])<174;++i) { character(x,y,chars[i],color); x+=(int)width(chars[i]); }
}
static int footer_y(void) { return editor_font[3]>16?220-editor_font[3]:204; }
static void right_text(int y,const char *s,u16 color) {
    u32 chars[64],n=from_utf8(chars,s,64),i,w=0;
    for(i=0;i<n;++i) w+=width(chars[i]);
    text(172-(int)w,y,s,color);
}
static void wide_text(int x,int y,const u16 *s,u16 color) {
    while(*s && x+(int)width(*s)<174) { character(x,y,*s,color); x+=(int)width(*s++); }
}
static int number(int x,int y,u32 n,u16 color) {
    char digits[12]; u32 count=0;
    do { digits[count++]=(char)('0'+n%10); n/=10; } while(n);
    while(count) { u32 c=(u8)digits[--count]; character(x,y,c,color); x+=(int)width(c); } return x;
}
static void commit(void) { tap_active=0; }
static void snapshot(void) {
    u32 i; for(i=0;i<len;++i) undo[i]=doc[i];
    undo_len=len; undo_pos=pos; undo_valid=1;
}
static void changed(void) { dirty=1; layout_dirty=1; notice=0; }
static int insert(u32 c) {
    u32 i;
    if(view==NAME || view==FIND) {
        if(field_len>=PATH_CAP-1) { notice="Слишком длинно"; return 0; }
        for(i=field_len;i>field_pos;--i) field[i]=field[i-1];
        field[field_pos++]=c; ++field_len;
    } else {
        if(len==CAP) { notice="Лимит: 32768 символов"; return 0; }
        snapshot();
        for(i=len;i>pos;--i) doc[i]=doc[i-1];
        doc[pos++]=c; ++len; changed();
    }
    return 1;
}
static void erase(void) {
    u32 i;
    commit();
    if(view==NAME || view==FIND) {
        if(!field_pos) return;
        --field_pos; --field_len;
        for(i=field_pos;i<field_len;++i) field[i]=field[i+1];
    } else if(pos) {
        snapshot(); --pos; --len;
        for(i=pos;i<len;++i) doc[i]=doc[i+1];
        changed();
    }
}
static void layout(void) {
    u32 i=0,x=0,last_break=0;
    if(!layout_dirty) return;
    row_count=1; rows[0]=0;
    while(i<len) {
        if(doc[i]=='\n') { rows[row_count++]=(u16)(i+1); x=last_break=0; }
        else {
            u32 w=width(doc[i]);
            if(x+w>164 && x) {
                u32 next=last_break>rows[row_count-1]?last_break:i;
                rows[row_count++]=(u16)next; x=last_break=0; i=next; continue;
            }
            x+=w;
            if(doc[i]==' ' || doc[i]=='\t') last_break=i+1;
        }
        ++i;
    }
    rows[row_count]=(u16)len; layout_dirty=0;
}
static u32 cursor_row(void) {
    u32 lo=0,hi=row_count;
    while(lo+1<hi) { u32 m=(lo+hi)/2; if(rows[m]<=pos) lo=m; else hi=m; }
    return lo;
}
static u32 row_end(u32 r) {
    u32 end=r+1<row_count?rows[r+1]:len;
    if(end>rows[r] && doc[end-1]=='\n') --end;
    /* A soft wrap boundary belongs to the following visual row. */
    else if(r+1<row_count && end>rows[r]) --end;
    return end;
}
static void move_vertical(int delta) {
    u32 r,start,x=0,i,end;
    int target;
    layout(); r=cursor_row();
    for(i=rows[r];i<pos;++i) x+=width(doc[i]);
    target=(int)r+delta;
    if(target<0) target=0; if(target>=(int)row_count) target=(int)row_count-1;
    start=rows[target]; end=row_end((u32)target); pos=start;
    for(i=start;i<end;++i) { u32 w=width(doc[i]); if(w>x) break; x-=w; ++pos; }
}

/* Decode to the undo buffer first: failed open never replaces the document. */
static int decode(u32 size) {
    u32 enc=UTF8,b=0,at=0,n=0,c=0,previous_cr=0,ending=0,seen_eol=0;
    decode_too_large=0;
    if(size>=2 && raw[0]==255 && raw[1]==254) { enc=UTF16LE; b=1; at=2; }
    else if(size>=2 && raw[0]==254 && raw[1]==255) { enc=UTF16BE; b=1; at=2; }
    else if(size>=3 && raw[0]==239 && raw[1]==187 && raw[2]==191) { b=1; at=3; }
    else {
        u32 probe=0;
        while(probe<size) if(utf8_next(raw,size,&probe,&c)!=1) { enc=CP1251; break; }
    }
    undo_valid=0;
    while(at<size) {
        if(enc==UTF8) { if(utf8_next(raw,size,&at,&c)!=1) return 0; }
        else if(enc==CP1251) { c=raw[at++]; if(c>=128) c=cp1251[c-128]; }
        else {
            if(at+2>size) return 0;
            c=enc==UTF16LE?(u32)raw[at]|((u32)raw[at+1]<<8):rd16(raw+at); at+=2;
            if(c>=0xd800 && c<=0xdbff) {
                u32 low;
                if(at+2>size) return 0;
                low=enc==UTF16LE?(u32)raw[at]|((u32)raw[at+1]<<8):rd16(raw+at); at+=2;
                if(low<0xdc00 || low>0xdfff) return 0;
                c=0x10000+((c-0xd800)<<10)+(low-0xdc00);
            } else if(c>=0xdc00 && c<=0xdfff) return 0;
        }
        if(!c || (c<32 && c!='\t' && c!='\r' && c!='\n')) return 0;
        if(previous_cr && c=='\n') { if(!seen_eol) { ending=1; seen_eol=1; } previous_cr=0; continue; }
        if(previous_cr && !seen_eol) { ending=2; seen_eol=1; }
        previous_cr=c=='\r';
        if(c=='\n' && !seen_eol) { ending=0; seen_eol=1; }
        if(c=='\r') c='\n';
        if(n>=CAP) { decode_too_large=1; return 0; }
        undo[n++]=c;
    }
    if(previous_cr && !seen_eol) ending=2;
    { u32 *swap=doc; doc=undo; undo=swap; }
    len=n; pos=top=0; encoding=enc; bom=b; eol=ending;
    dirty=0; layout_dirty=1;
    return 1;
}
static int emit(u32 c,u32 *n) {
    if(*n+4>RAW_CAP) return 0;
    if(encoding==CP1251) {
        u32 i;
        if(c<128) raw[(*n)++]=(u8)c;
        else {
            for(i=0;i<128 && cp1251[i]!=c;++i) {}
            if(i==128) return 0;
            raw[(*n)++]=(u8)(i+128);
        }
    } else if(encoding==UTF16LE || encoding==UTF16BE) {
        u32 units[2],count=1,i;
        units[0]=c;
        if(c>=65536) { c-=65536; units[0]=0xd800+(c>>10); units[1]=0xdc00+(c&1023); count=2; }
        for(i=0;i<count;++i) {
            u32 v=units[i];
            raw[(*n)++]=(u8)(encoding==UTF16LE?v:v>>8);
            raw[(*n)++]=(u8)(encoding==UTF16LE?v>>8:v);
        }
    } else {
        if(c<128) raw[(*n)++]=(u8)c;
        else {
            if(c<2048) raw[(*n)++]=(u8)(0xc0|(c>>6));
            else {
                if(c<65536) raw[(*n)++]=(u8)(0xe0|(c>>12));
                else { raw[(*n)++]=(u8)(0xf0|(c>>18)); raw[(*n)++]=(u8)(0x80|((c>>12)&63)); }
                raw[(*n)++]=(u8)(0x80|((c>>6)&63));
            }
            raw[(*n)++]=(u8)(0x80|(c&63));
        }
    }
    return 1;
}
static int encode(u32 *size) {
    u32 i,n=0;
    if(encoding==UTF8 && bom) { raw[n++]=239; raw[n++]=187; raw[n++]=191; }
    if(encoding==UTF16LE || encoding==UTF16BE) {
        raw[n++]=(u8)(encoding==UTF16LE?255:254); raw[n++]=(u8)(encoding==UTF16LE?254:255);
    }
    for(i=0;i<len;++i) {
        u32 c=doc[i];
        if(c=='\n' && eol) { if(!emit('\r',&n)) return 0; if(eol==2) continue; }
        if(!emit(c,&n)) return 0;
    }
    *size=n; return 1;
}
static int exists(const u16 *name) {
    u32 h=api->open_wide(name); if(!h) return 0; api->close(h); return 1;
}
static int join(u16 *out,const u16 *base,const u16 *name) {
    u32 a=wide_len(base),b=wide_len(name),i;
    if(a+b>=PATH_CAP) return 0;
    for(i=0;i<a;++i) out[i]=base[i];
    for(i=0;i<=b;++i) out[a+i]=name[i];
    return 1;
}
static int scratch_name(u16 *out,const u16 *destination,const char *extension) {
    u32 end=0,i,k;
    for(i=0;destination[i];++i) if(destination[i]=='\\') end=i+1;
    if(end+13>=PATH_CAP) return 0;
    for(i=0;i<end;++i) out[i]=destination[i];
    for(k=0;k<1000;++k) {
        const char *prefix="GO1E";
        for(i=0;i<4;++i) out[end+i]=(u16)prefix[i];
        out[end+4]=(u16)('0'+k/100); out[end+5]=(u16)('0'+k/10%10); out[end+6]=(u16)('0'+k%10);
        out[end+7]='.';
        for(i=0;i<3;++i) out[end+8+i]=(u16)extension[i];
        out[end+11]=0;
        if(!exists(out)) return 1;
    }
    return 0;
}
static int write_verified(const u16 *destination,const u8 *data,u32 size) {
    u16 temp[PATH_CAP],backup[PATH_CAP];
    u32 h,offset=0,old;
    if(!scratch_name(temp,destination,"TMP") || !scratch_name(backup,destination,"BAK")) { notice="Нет временного имени"; return 0; }
    h=api->create(temp);
    if(!h) { notice="Не удалось создать файл"; return 0; }
    while(offset<size) {
        u32 chunk=size-offset,n;
        if(chunk>1024) chunk=1024;
        n=api->write(h,data+offset,chunk);
        if(!n || n>chunk) { api->close(h); api->remove(temp); notice="Ошибка записи. Оригинал цел"; return 0; }
        offset+=n;
    }
    api->close(h);
    /* Read back all bytes before replacing the destination. */
    h=api->open_wide(temp);
    if(!h) { api->remove(temp); notice="Ошибка проверки записи"; return 0; }
    if(api->file_size(h)!=size) { api->close(h); api->remove(temp); notice="Неверный размер записи"; return 0; }
    offset=0;
    while(offset<size) {
        u8 check[256]; u32 chunk=size-offset,n,i;
        if(chunk>256) chunk=256;
        n=api->read(h,check,chunk);
        if(!n || n>chunk) break;
        for(i=0;i<n && check[i]==data[offset+i];++i) {}
        if(i!=n) break;
        offset+=n;
    }
    api->close(h);
    if(offset!=size) { api->remove(temp); notice="Ошибка проверки записи"; return 0; }
    old=exists(destination);
    if(old && api->rename(destination,backup)) { api->remove(temp); notice="Не удалось заменить файл"; return 0; }
    if(api->rename(temp,destination)) {
        if(old && api->rename(backup,destination)) { notice="Оригинал в GO1E*.BAK"; return 0; }
        api->remove(temp); notice="Сохранение отменено"; return 0;
    }
    if(old) api->remove(backup);
    return 1;
}
static int save_file(const u16 *destination) {
    u32 size;
    if(stream_active) { notice="Большой файл: только чтение"; return 0; }
    if(!encode(&size)) { notice="Символы не входят в CP1251"; return 0; }
    if(!write_verified(destination,raw,size)) return 0;
    wide_copy(path,destination); dirty=0; notice="Сохранено"; return 1;
}
static void load_settings(void) {
    u8 data[8]; u32 h=api->open_wide(settings_path);
    font_index=1;
    if(h) {
        if(api->file_size(h)==8 && api->read(h,data,8)==8 &&
           data[0]=='E' && data[1]=='D' && data[2]=='C' && data[3]=='F' &&
           data[4]==1 && data[5]<3 && data[6]==0 && data[7]==(u8)(data[5]^0xa5)) font_index=data[5];
        api->close(h);
    }
    editor_font=fonts[font_index]; layout_dirty=1;
}
static void set_font(u32 index) {
    u8 data[8]={'E','D','C','F',1,0,0,0};
    commit(); font_index=index; editor_font=fonts[index]; layout_dirty=1;
    data[5]=(u8)index; data[7]=(u8)(index^0xa5);
    if(write_verified(settings_path,data,8)) notice="Шрифт сохранён";
    else notice="Шрифт: ошибка записи";
}
static int load_file(const u16 *name) {
    u32 h=api->open_wide(name),size,at=0;
    if(!h) { notice="Файл не открывается"; return 0; }
    size=api->file_size(h);
    if(size==GO1_ERROR) { api->close(h); notice="Ошибка размера файла"; return 0; }
    if(size>RAW_CAP) { api->close(h); return stream_open(name); }
    while(at<size) {
        u32 n=api->read(h,raw+at,size-at);
        if(!n || n>size-at) { api->close(h); notice="Ошибка чтения"; return 0; }
        at+=n;
    }
    api->close(h);
    if(!decode(size)) {
        if(decode_too_large) return stream_open(name);
        notice="Не текст или неверная кодировка"; return 0;
    }
    stream_close();
    wide_copy(path,name); notice="Открыто"; return 1;
}
static int supported(const u16 *name) {
    u32 n=wide_len(name);
    return (n>=4 && name[n-4]=='.' && lower(name[n-3])=='t' && lower(name[n-2])=='x' && lower(name[n-1])=='t') ||
           (n>=3 && name[n-3]=='.' && lower(name[n-2])=='m' && lower(name[n-1])=='d');
}
static int item_before(const Item *a,const Item *b) {
    u32 i=0;
    if(a->directory!=b->directory) return a->directory>b->directory;
    while(a->name[i] && lower(a->name[i])==lower(b->name[i])) ++i;
    return lower(a->name[i])<lower(b->name[i]);
}
static void scan(void) {
    static const u16 star[]={'*',0};
    u16 pattern[PATH_CAP]; Go1FindEntry entry; u32 h,i,j;
    item_count=item_selected=list_truncated=0;
    if(!join(pattern,folder,star)) { notice="Слишком длинный путь"; return; }
    h=api->find_first(pattern,&entry);
    if(h) {
        do {
            if(entry.name[0]=='.' && (!entry.name[1] || (entry.name[1]=='.' && !entry.name[2]))) continue;
            if(!(entry.attributes&GO1_ATTR_DIRECTORY) && !supported(entry.name)) continue;
            if(item_count==FILES) { list_truncated=1; continue; }
            wide_copy(items[item_count].name,entry.name);
            items[item_count++].directory=!!(entry.attributes&GO1_ATTR_DIRECTORY);
        } while(!api->find_next(h,&entry));
        api->find_close(h);
    }
    for(i=1;i<item_count;++i) for(j=i;j && item_before(&items[j],&items[j-1]);--j) {
        u16 t[PATH_CAP]; u32 d=items[j].directory;
        wide_copy(t,items[j].name); wide_copy(items[j].name,items[j-1].name); items[j].directory=items[j-1].directory;
        wide_copy(items[j-1].name,t); items[j-1].directory=d;
    }
    view=BROWSE;
}
#include "reader.c"
#include "stream.c"

static void perform(u32 action) {
    after_save=NOTHING; commit(); notice=0;
    if(action==QUIT) { api->exit(); return; }
    if(action==OPEN_FILE) { scan(); return; }
    if(action==NEW_TXT || action==NEW_MD) {
        stream_close();
        reader_active=0;
        len=pos=top=0; path[0]=0; dirty=undo_valid=0; encoding=UTF8; bom=eol=0; layout_dirty=1;
        new_markdown=action==NEW_MD;
        field_len=from_utf8(field,action==NEW_MD?"NOTE.MD":"NOTE.TXT",PATH_CAP-1);
    }
    view=home_view();
}
static void request(u32 action) {
    commit();
    if(dirty) { after_save=action; confirm_choice=0; view=ASK_DIRTY; }
    else perform(action);
}
static void name_dialog(void) {
    u32 i,start=0;
    if(path[0]) {
        for(i=0;path[i];++i) if(path[i]=='\\') start=i+1;
        field_len=0;
        for(i=start;path[i] && field_len<PATH_CAP-1;++i) field[field_len++]=path[i];
    } else field_len=from_utf8(field,new_markdown?"NOTE.MD":"NOTE.TXT",PATH_CAP-1);
    field_pos=field_len; view=NAME; commit(); notice=0;
}
static void saved(void) {
    u32 action=after_save;
    view=home_view(); after_save=NOTHING;
    if(action) perform(action);
}
static void save_current(void) {
    commit();
    if(!path[0]) { name_dialog(); return; }
    if(save_file(path)) saved(); else { view=home_view(); after_save=NOTHING; }
}
static void submit_name(void) {
    u16 name[PATH_CAP]; u32 i;
    commit();
    if(!field_len || field[field_len-1]=='.' || field[field_len-1]==' ') { notice="Неверное имя файла"; return; }
    for(i=0;i<field_len;++i) {
        u32 c=field[i];
        if(c<32 || c>65535 || c=='\\' || c=='/' || c==':' || c=='*' || c=='?' || c=='"' || c=='<' || c=='>' || c=='|') { notice="Недопустимый символ имени"; return; }
        name[i]=(u16)c;
    }
    name[field_len]=0;
    if(!supported(name)) { notice="Нужно расширение .txt / .md"; return; }
    if(!join(candidate,folder,name)) { notice="Слишком длинный путь"; return; }
    if(!same_path(candidate,path) && exists(candidate)) { view=ASK_OVERWRITE; confirm_choice=1; return; }
    if(save_file(candidate)) saved();
}
static void find_next(int again) {
    u32 i,j,start=pos+(again && pos<len?1:0);
    commit();
    if(!query_len) { notice="Сначала введите поиск"; return; }
    for(i=0;i<len;++i) {
        u32 at=(start+i)%len;
        for(j=0;j<query_len && at+j<len && lower(doc[at+j])==lower(query[j]);++j) {}
        if(j==query_len) { pos=at; notice="Найдено"; return; }
    }
    notice="Не найдено";
}
static void line_clip(int cut) {
    u32 a=pos,b=pos,i;
    while(a && doc[a-1]!='\n') --a;
    while(b<len && doc[b]!='\n') ++b;
    if(b<len) ++b;
    if(b-a>2048) { notice="Строка >2048 символов"; return; }
    clip_len=b-a;
    for(i=0;i<clip_len;++i) clip[i]=doc[a+i];
    if(cut && clip_len) {
        snapshot(); for(i=b;i<len;++i) doc[a+i-b]=doc[i];
        len-=clip_len; pos=a; changed();
    }
    notice=cut?"Строка вырезана":"Строка скопирована";
}
static void reader_menu_action(void) {
    view=READER; notice=0;
    switch(selected) {
    case 0: read_leave(); break;
    case 1: request(OPEN_FILE); break;
    case 2: view=FONT_SIZE; font_choice=font_index; break;
    case 3: if(stream_active) stream_home(); else read_top=0; break;
    case 4: if(stream_active) stream_end(); else read_top=read_max_top(); break;
    case 5: view=HELP; help_page=3; break;
    case 6: request(QUIT); break;
    case 7: if(stream_active) { view=DISK_ENCODING; encoding_choice=stream_encoding; } break;
    default: break;
    }
}
static void menu_action(void) {
    u32 i;
    if(reader_active) { reader_menu_action(); return; }
    view=EDIT; commit(); notice=0;
    switch(selected) {
    case 0: save_current(); break;
    case 1: name_dialog(); break;
    case 2: request(OPEN_FILE); break;
    case 3: request(NEW_TXT); break;
    case 4: request(NEW_MD); break;
    case 5:
        if(undo_valid) {
            u32 *swap=doc,n=len,p=pos;
            doc=undo; undo=swap; len=undo_len; pos=undo_pos; undo_len=n; undo_pos=p; changed();
        } else notice="Нет действия для отмены";
        break;
    case 6:
        field_len=query_len; for(i=0;i<query_len;++i) field[i]=query[i];
        field_pos=field_len; view=FIND; break;
    case 7: find_next(1); break;
    case 8: case 9: line_clip(selected==9); break;
    case 10:
        if(clip_len>CAP-len) { notice="Не хватает места"; break; }
        if(!clip_len) { notice="Буфер пуст"; break; }
        snapshot(); for(i=len;i>pos;--i) doc[i+clip_len-1]=doc[i-1];
        for(i=0;i<clip_len;++i) doc[pos+i]=clip[i];
        pos+=clip_len; len+=clip_len; changed(); break;
    case 11: pos=0; break;
    case 12: pos=len; break;
    case 13: move_vertical(-(int)visible_rows()); break;
    case 14: move_vertical((int)visible_rows()); break;
    case 15: encoding=(encoding+1)%4; bom=encoding==UTF16LE || encoding==UTF16BE; dirty=1; break;
    case 16: eol=(eol+1)%3; dirty=1; break;
    case 17: view=FONT_SIZE; font_choice=font_index; break;
    case 18: view=HELP; help_page=0; break;
    case 19: request(QUIT); break;
    case 20: read_enter(); break;
    default: break;
    }
}
static const char *const latin[10] = {" 0",".,!?-_:;()[]{}#*`/\\\"'@+=<>|&%$1","abc2","def3","ghi4","jkl5","mno6","pqrs7","tuv8","wxyz9"};
static const char *const russian[10] = {" 0",".,!?-_:;()[]{}#*`/\\\"'@+=<>|&%$1","абвг2","деёжз3","ийкл4","мноп5","рсту6","фхцч7","шщъы8","ьэюя9"};
static const char *const modes[] = {"абв", "АБВ", "abc", "ABC", "123"};
static void type_key(u32 key) {
    u32 choices[48],n,index,c,now=api->ms();
    if(input_mode==4) { commit(); insert('0'+key); return; }
    n=from_utf8(choices,input_mode<2?russian[key]:latin[key],48);
    if(tap_active && tap_key==key && now-tap_time<900) {
        tap_index=(tap_index+1)%n; index=tap_at;
    } else {
        commit(); tap_index=0;
        index=view==NAME || view==FIND?field_pos:pos;
        if(!insert(choices[0])) return;
        tap_at=index; tap_key=key; tap_active=1;
    }
    c=choices[tap_index];
    if(input_mode==1 || input_mode==3) {
        if(c>='a' && c<='z') c-=32;
        else if(c>=0x430 && c<=0x44f) c-=32;
        else if(c==0x451) c=0x401;
    }
    if(view==NAME || view==FIND) field[index]=c;
    else { doc[index]=c; changed(); }
    tap_time=now;
}

static void browser_key(u32 key) {
    if(key==GO1_UP && item_selected) --item_selected;
    else if(key==GO1_DOWN && item_selected+1<item_count) ++item_selected;
    else if(key==GO1_LEFT) {
        u32 n=wide_len(folder);
        if(n>3) { --n; while(n>3 && folder[n-1]!='\\') --n; folder[n]=0; scan(); }
    } else if(key==GO1_OK && item_count) {
        u16 target[PATH_CAP];
        if(!join(target,folder,items[item_selected].name)) { notice="Слишком длинный путь"; return; }
        if(items[item_selected].directory) {
            u32 n=wide_len(target);
            if(n+1>=PATH_CAP) { notice="Слишком длинный путь"; return; }
            target[n]='\\'; target[n+1]=0; wide_copy(folder,target); scan();
        } else if(load_file(target)) {
            if(reader_active) read_build(0);
            view=home_view();
        }
    } else if(key==GO1_SOFT_LEFT) scan();
    else if(key==GO1_SOFT_RIGHT) view=home_view();
}
static void key_event(u32 key,int repeat) {
    int field_view=view==NAME || view==FIND;
    if(repeat && key!=GO1_UP && key!=GO1_DOWN && key!=GO1_LEFT && key!=GO1_RIGHT && !(view==EDIT && key==GO1_SOFT_RIGHT)) return;
    if(key==GO1_END && !field_view) { request(QUIT); return; }
    if(view==DISK_ENCODING) {
        if(key==GO1_UP) encoding_choice=(encoding_choice+3)%4;
        if(key==GO1_DOWN) encoding_choice=(encoding_choice+1)%4;
        if(key==GO1_SOFT_RIGHT) view=READER;
        if(key==GO1_OK || key==GO1_SOFT_LEFT) {
            if(stream_change_encoding(encoding_choice)) view=READER;
        }
        return;
    }
    if(view==READER) {
        if(stream_job) {
            stream_job=0; notice="Переход отменён";
            if(key==GO1_SOFT_RIGHT) return;
        }
        if(key==GO1_UP || key==GO1_2) read_scroll(-1);
        if(key==GO1_DOWN || key==GO1_8) read_scroll(1);
        if(key==GO1_LEFT || key==GO1_4) read_scroll(-(int)read_visible());
        if(key==GO1_RIGHT || key==GO1_6 || key==GO1_OK || key==GO1_5) read_scroll((int)read_visible());
        if(key==GO1_1) { if(stream_active) stream_home(); else read_top=0; }
        if(key==GO1_3) { if(stream_active) stream_end(); else read_top=read_max_top(); }
        if(key==GO1_SOFT_RIGHT) read_leave();
        if(key==GO1_SOFT_LEFT) { selected=0; view=MENU; }
        if(key==GO1_STAR) { view=FONT_SIZE; font_choice=font_index; }
        return;
    }
    if(view==FONT_SIZE) {
        if(key==GO1_UP) font_choice=(font_choice+2)%3;
        if(key==GO1_DOWN) font_choice=(font_choice+1)%3;
        if(key==GO1_OK || key==GO1_SOFT_LEFT) {
            u32 anchor=reader_active && read_len?read_source[read_rows[read_top]]:0;
            set_font(font_choice);
            if(reader_active) read_build(anchor);
            view=home_view();
        }
        if(key==GO1_SOFT_RIGHT) view=MENU;
        return;
    }
    if(view==BROWSE) { browser_key(key); return; }
    if(view==MENU) {
        u32 count=reader_active?READER_MENU_COUNT-(stream_active?0:1):MENU_COUNT;
        if(key==GO1_UP) selected=(selected+count-1)%count;
        if(key==GO1_DOWN) selected=(selected+1)%count;
        if(key==GO1_OK || key==GO1_SOFT_LEFT) menu_action();
        if(key==GO1_SOFT_RIGHT) view=home_view();
        return;
    }
    if(view==HELP) {
        if(key==GO1_RIGHT || key==GO1_DOWN || key==GO1_OK) help_page=(help_page+1)%4;
        if(key==GO1_LEFT || key==GO1_UP) help_page=(help_page+3)%4;
        if(key==GO1_SOFT_RIGHT || key==GO1_SOFT_LEFT) view=home_view();
        return;
    }
    if(view==ASK_DIRTY || view==ASK_OVERWRITE) {
        u32 count=view==ASK_DIRTY?3:2;
        if(key==GO1_UP) confirm_choice=(confirm_choice+count-1)%count;
        if(key==GO1_DOWN) confirm_choice=(confirm_choice+1)%count;
        if(key==GO1_SOFT_RIGHT) { view=home_view(); after_save=NOTHING; }
        if(key==GO1_OK || key==GO1_SOFT_LEFT) {
            if(view==ASK_DIRTY) {
                if(confirm_choice==0) save_current();
                else if(confirm_choice==1) perform(after_save);
                else { view=home_view(); after_save=NOTHING; }
            } else if(confirm_choice==0) { if(save_file(candidate)) saved(); else view=NAME; }
            else view=NAME;
        }
        return;
    }
    if(key>=GO1_1 && key<=GO1_9) { type_key(key-GO1_1+1); return; }
    if(key==GO1_0) { type_key(0); return; }
    if(key==GO1_STAR) { commit(); input_mode=(input_mode+1)%5; return; }
    if(key==GO1_HASH) { commit(); insert(field_view?'.':'\n'); return; }
    commit();
    if(key==GO1_END) {
        if(field_view) { view=home_view(); after_save=NOTHING; notice=0; }
        else request(QUIT);
        return;
    }
    if(field_view) {
        if(key==GO1_LEFT && field_pos) --field_pos;
        if(key==GO1_RIGHT && field_pos<field_len) ++field_pos;
        if(key==GO1_SOFT_RIGHT) erase();
        if(key==GO1_UP) field_pos=0;
        if(key==GO1_DOWN) field_pos=field_len;
        if(key==GO1_OK || key==GO1_SOFT_LEFT) {
            if(view==NAME) submit_name();
            else {
                u32 i; query_len=field_len; for(i=0;i<field_len;++i) query[i]=field[i];
                view=EDIT; find_next(0);
            }
        }
    } else {
        if(key==GO1_LEFT && pos) --pos;
        if(key==GO1_RIGHT && pos<len) ++pos;
        if(key==GO1_UP) move_vertical(-1);
        if(key==GO1_DOWN) move_vertical(1);
        if(key==GO1_OK) insert('\n');
        if(key==GO1_SOFT_RIGHT) erase();
        if(key==GO1_SOFT_LEFT) { selected=0; view=MENU; }
    }
}

static void draw_edit(void) {
    u32 r,i,cur,line=1,column=1;
    int x;
    layout(); cur=cursor_row();
    if(cur<top) top=cur;
    if(cur>=top+visible_rows()) top=cur-visible_rows()+1;
    for(r=top;r<row_count && r<top+visible_rows();++r) {
        int y=21+(int)(r-top)*(int)line_height();
        u32 end=r+1<row_count?rows[r+1]:len;
        x=4;
        for(i=rows[r];i<end;++i) {
            if(i==pos) fill(x,y,1,(int)line_height(),BLUE);
            if(doc[i]=='\n') break;
            character(x,y,doc[i],FG); x+=(int)width(doc[i]);
        }
        if(r==cur && pos==end) fill(x,y,1,(int)line_height(),BLUE);
    }
    for(i=0;i<pos;++i) { if(doc[i]=='\n') { ++line; column=1; } else ++column; }
    x=number(4,186,line,MUTED); text(x,186,":",MUTED); x=number(x+4,186,column,MUTED);
    (void)x;
    text(83,186,encoding==UTF8?"UTF-8":encoding==UTF16LE?"U16LE":encoding==UTF16BE?"U16BE":"1251",MUTED);
    text(139,186,eol==0?"LF":eol==1?"CRLF":"CR",MUTED);
    /* Position thumb, separate from editable text. */
    fill(174,21,2,164,0xd6b8);
    fill(174,21+(int)(top*150/row_count),2,14,BLUE);
}
static void draw_field(void) {
    u32 start=0,i,total=0;
    int x=5;
    text(4,28,view==NAME?"Имя в текущей папке:":"Поиск без учёта регистра:",FG);
    if(view==NAME) wide_text(4,48,folder,MUTED);
    for(i=0;i<field_pos;++i) total+=width(field[i]);
    while(total>150 && start<field_pos) total-=width(field[start++]);
    fill(2,76,172,(int)line_height()+8,WHITE);
    for(i=start;i<field_len && x+(int)width(field[i])<171;++i) {
        if(i==field_pos) fill(x,80,1,(int)line_height(),BLUE);
        character(x,80,field[i],FG); x+=(int)width(field[i]);
    }
    if(i==field_pos) fill(x,80,1,(int)line_height(),BLUE);
    text(4,111,"* язык   0 пробел",MUTED);
    text(4,132,"# точка   справа: стереть",MUTED);
    text(4,155,"Красная: отмена",MUTED);
}
static void draw(void) {
    u32 i,start,visible=visible_rows();
    screen=api->screen(); if(!screen) return;
    fill(0,0,176,220,BG); fill(0,0,176,19,BLUE); fill(0,203,176,17,BLUE);
    if(view==READER) read_draw();
    else if(view==EDIT) {
        u32 base=0;
        for(i=0;path[i];++i) if(path[i]=='\\') base=i+1;
        if(path[0]) wide_text(4,1,path+base,WHITE); else text(4,1,"Новый документ",WHITE);
        if(dirty) { fill(158,0,18,19,BLUE); text(162,1,"*",WHITE); }
        draw_edit(); text(4,footer_y(),"Меню",WHITE); text(75,footer_y(),modes[input_mode],WHITE); right_text(footer_y(),"Стереть",WHITE);
    } else if(view==NAME || view==FIND) {
        text(4,1,view==NAME?"Сохранить как":"Найти",WHITE); draw_field();
        text(4,footer_y(),"OK: готово",WHITE); text(92,footer_y(),modes[input_mode],WHITE);
    } else if(view==MENU) {
        u32 count=reader_active?READER_MENU_COUNT-(stream_active?0:1):MENU_COUNT;
        text(4,1,"Меню редактора",WHITE);
        start=selected>=visible?selected-visible+1:0;
        for(i=start;i<count && i<start+visible;++i) {
            int y=22+(int)(i-start)*(int)line_height();
            if(i==selected) fill(0,y,172,(int)line_height(),BLUE);
            text(4,y,reader_active?(stream_active && i==0?"Закрыть файл":reader_menu[i]):menu[i],i==selected?WHITE:FG);
        }
        scrollbar(22,visible*line_height(),count,visible,start);
        text(4,footer_y(),"Выбрать",WHITE); right_text(footer_y(),"Назад",WHITE);
    } else if(view==BROWSE) {
        text(4,1,"Открыть TXT / MD",WHITE); wide_text(4,22,folder,MUTED);
        start=item_selected>=visible-2?item_selected-visible+3:0;
        for(i=start;i<item_count && i<start+visible-2;++i) {
            int y=43+(int)(i-start)*(int)line_height();
            if(i==item_selected) fill(0,y,172,(int)line_height(),BLUE);
            text(3,y,items[i].directory?">":" ",i==item_selected?WHITE:FG);
            wide_text(13,y,items[i].name,i==item_selected?WHITE:FG);
        }
        scrollbar(43,(visible-2)*line_height(),item_count,visible-2,start);
        if(!item_count) text(4,67,"Папка пуста",MUTED);
        if(list_truncated) text(4,184,"Показаны первые 96",MUTED);
        text(4,footer_y(),"Обнов.",WHITE); text(67,footer_y(),"< вверх",WHITE); right_text(footer_y(),"Назад",WHITE);
    } else if(view==ASK_DIRTY || view==ASK_OVERWRITE) {
        const char *const answers[]={"Сохранить", "Отбросить", "Отмена"};
        text(4,1,"Подтверждение",WHITE);
        text(4,32,view==ASK_DIRTY?"Есть несохранённый текст":"Заменить существующий?",FG);
        for(i=0;i<(view==ASK_DIRTY?3u:2u);++i) {
            int y=71+(int)i*26;
            if(i==confirm_choice) fill(0,y,176,23,BLUE);
            text(5,y,view==ASK_DIRTY?answers[i]:(i==0?"Заменить":"Назад"),i==confirm_choice?WHITE:FG);
        }
        text(4,footer_y(),"OK: выбрать",WHITE); right_text(footer_y(),"Отмена",WHITE);
    } else if(view==DISK_ENCODING) {
        static const char *const names[]={"UTF-8", "UTF-16 LE", "UTF-16 BE", "Windows-1251"};
        text(4,1,"Кодировка чтения",WHITE); text(4,28,"Откроет с начала файла",MUTED);
        for(i=0;i<4;++i) {
            int y=61+(int)i*26;
            if(i==encoding_choice) fill(0,y,176,23,BLUE);
            text(5,y,names[i],i==encoding_choice?WHITE:FG);
        }
        text(4,footer_y(),"Применить",WHITE); right_text(footer_y(),"Назад",WHITE);
    } else if(view==FONT_SIZE) {
        static const char *const sizes[]={"Мелкий (10)","Обычный (12)","Крупный (14)"};
        text(4,1,"Размер шрифта",WHITE);
        text(4,28,"Для всего редактора",MUTED);
        for(i=0;i<3;++i) {
            int y=65+(int)i*31;
            if(i==font_choice) fill(0,y,176,26,BLUE);
            text(5,y+3,sizes[i],i==font_choice?WHITE:FG);
        }
        text(4,footer_y(),"Применить",WHITE); right_text(footer_y(),"Назад",WHITE);
    } else {
        static const char *const help[4][8]={
            {"Ввод с клавиатуры", "2–9: несколько нажатий", "0: пробел / цифра 0", "1: знаки и Markdown", "*: абв / АБВ / abc / 123", "OK или #: новая строка", "Стрелки: курсор", "Справа: стереть слева"},
            {"Файлы и изменения", "Слева: меню действий", "Поиск, отмена / повтор", "Копировать / вырезать", "текущую строку, вставить", "В окне имени: # точка", "Красная: выйти с выбором", "Долгое справа: авар. выход"},
            {"TXT и Markdown", "MD: правка и чтение", "UTF-8 / UTF-16 / CP1251", "Кодировка меняется в меню", "LF / CRLF / CR в меню", "Правка: 32768 знаков", "Буфер строки: 2048", "< > страницы справки"},
            {"Режим чтения", "Вверх / вниз: строка", "Влево / вправо: страница", "OK / 5: листать вперёд", "1: начало   3: конец", "*: размер шрифта", "Справа: редактировать", "Слева: меню чтения"}
        };
        text(4,1,"Справка",WHITE);
        for(i=0;i<8;++i) text(4,24+(int)i*21,help_page==3 && i==6 && stream_active?"Справа: закрыть файл":help[help_page][i],i?FG:BLUE);
        text(4,footer_y(),"< > страница",WHITE); number(105,footer_y(),help_page+1,WHITE); right_text(footer_y(),"Назад",WHITE);
    }
    if(notice) { fill(0,166,174,19,0xffb0); text(3,167,notice,FG); }
    api->flush(0,0,176,220);
}

__attribute__((used,section(".entry")))
u32 go1_main(const Go1Api *program_api,u32 message,u32 parameter) {
    api=program_api;
    if(api->size<__builtin_offsetof(Go1Api,rename)+sizeof(api->rename)) {
        if(message==GO1_OPEN || message==GO1_PAINT) api->text(60,"Needs newer CUT firmware",0xffff);
        if(message==GO1_KEY_SOFT_RIGHT) api->exit();
        return 1;
    }
    if(message==GO1_CLOSE) { stream_close(); api->timer(0,0); return 1; }
    if(message==GO1_OPEN) {
        doc=storage[0]; undo=storage[1];
        len=pos=dirty=undo_valid=top=clip_len=query_len=0;
        reader_active=0;
        stream_active=stream_job=0;
        folder[0]='E'; folder[1]=':'; folder[2]='\\'; folder[3]=0; path[0]=0;
        input_mode=0; encoding=UTF8; bom=eol=new_markdown=0; layout_dirty=1;
        load_settings();
        after_save=NOTHING; field_len=from_utf8(field,"NOTE.TXT",PATH_CAP-1);
        view=EDIT; notice="Меню → Справка: управление";
        timer_id=api->timer(150,1);
    } else if(message==GO1_TIMER) {
        if(parameter==timer_id && stream_job) { stream_tick(); draw(); return 1; }
        if(parameter!=timer_id || !tap_active || api->ms()-tap_time<900) return 1;
        commit(); /* The next press starts a new letter even on the same key. */
    } else if(message==GO1_PAINT) {
        /* repaint */
    } else if(GO1_KIND(message)==GO1_PRESS || GO1_KIND(message)==GO1_REPEAT) {
        notice=0; key_event(GO1_CODE(message),GO1_KIND(message)==GO1_REPEAT);
    } else return 1;
    draw(); return 1;
}
