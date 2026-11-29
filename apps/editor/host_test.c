/* Host harness for editor.c: real input/rendering, deterministic card failures. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "editor.c"

#define HOST_CAP (2*1024*1024)
typedef struct { u16 name[PATH_CAP]; u8 *data; u32 size,at,used,directory; } HostFile;
static HostFile disk[16];
static u16 lcd[176*220];
static u32 now,write_limit,fail_write,fail_rename,rename_calls,exit_called,read_limit,corrupt_read;
static u32 fail_read_at,write_calls,close_calls;
static Go1Api host;
static u32 h_open(const u16 *name) {
    u32 i;
    for(i=0;i<16;++i) if(disk[i].used && same_path(disk[i].name,name)) { disk[i].at=0; return i+1; }
    return 0;
}
static u32 h_create(const u16 *name) {
    u32 i=h_open(name);
    if(i) { disk[i-1].size=0; return i; }
    for(i=0;i<16;++i) if(!disk[i].used) {
        if(!disk[i].data) { disk[i].data=malloc(HOST_CAP); assert(disk[i].data); }
        disk[i].used=1; disk[i].size=disk[i].at=0; wide_copy(disk[i].name,name); return i+1;
    }
    return 0;
}
static void h_close(u32 h) { (void)h; ++close_calls; }
static u32 h_seek(u32 h,u32 offset) {
    if(offset>disk[h-1].size) return GO1_ERROR;
    disk[h-1].at=offset; return 0;
}
static u32 h_size(u32 h) { return disk[h-1].size; }
static u32 h_read(u32 h,void *buffer,u32 count) {
    HostFile *f=&disk[h-1];
    if(f->at>=fail_read_at) return GO1_ERROR;
    if(count>f->size-f->at) count=f->size-f->at;
    if(read_limit && count>read_limit) count=read_limit;
    if(count>fail_read_at-f->at) count=fail_read_at-f->at;
    memcpy(buffer,f->data+f->at,count); f->at+=count;
    if(corrupt_read && count) ((u8 *)buffer)[0]^=1;
    return count;
}
static u32 h_write(u32 h,const void *buffer,u32 count) {
    HostFile *f=&disk[h-1];
    ++write_calls;
    if(fail_write) return GO1_ERROR;
    if(write_limit && count>write_limit) count=write_limit;
    if(count>HOST_CAP-f->at) return GO1_ERROR;
    memcpy(f->data+f->at,buffer,count); f->at+=count; f->size=f->at; return count;
}
static u32 h_remove(const u16 *name) {
    u32 h=h_open(name); if(!h) return 5; disk[h-1].used=0; return 0;
}
static u32 h_rename(const u16 *from,const u16 *to) {
    u32 h;
    ++rename_calls;
    if(fail_rename==rename_calls || (fail_rename==99 && rename_calls>=2)) return 5;
    h=h_open(from);
    if(!h || h_open(to)) return 5;
    wide_copy(disk[h-1].name,to); return 0;
}
static u16 *h_screen(void) { return lcd; }
static void h_flush(u32 x,u32 y,u32 w,u32 h) { assert(x+w<=176 && y+h<=220); }
static u32 h_ms(void) { return now; }
static u32 h_timer(u32 ms,u32 periodic) { (void)periodic; return ms?7:0; }
static void h_exit(void) { ++exit_called; }
static u16 search_prefix[PATH_CAP];
static u32 search_index;
static u32 h_find_next(u32 search,Go1FindEntry *entry) {
    u32 i,n=wide_len(search_prefix); (void)search;
    while(search_index<16) {
        HostFile *f=&disk[search_index++];
        if(!f->used) continue;
        for(i=0;i<n && lower(f->name[i])==lower(search_prefix[i]);++i) {}
        if(i!=n || !f->name[n]) continue;
        for(i=n;f->name[i] && f->name[i]!='\\';++i) {}
        if(f->name[i]) continue;
        wide_copy(entry->name,f->name+n); entry->size=f->size;
        entry->attributes=f->directory?GO1_ATTR_DIRECTORY:0;
        return 0;
    }
    return 1;
}
static u32 h_find_first(const u16 *pattern,Go1FindEntry *entry) {
    u32 n=wide_len(pattern); wide_copy(search_prefix,pattern); search_prefix[n-1]=0; search_index=0;
    return h_find_next(1,entry)?0:1;
}
static void h_find_close(u32 search) { (void)search; }
static void init(void) {
    memset(disk,0,sizeof(disk)); memset(&host,0,sizeof(host));
    now=write_limit=fail_write=fail_rename=rename_calls=exit_called=read_limit=corrupt_read=0;
    fail_read_at=GO1_ERROR; write_calls=close_calls=0;
    host.version=1; host.size=sizeof(host); host.open_wide=h_open; host.create=h_create;
    host.close=h_close; host.file_size=h_size; host.read=h_read; host.write=h_write;
    host.remove=h_remove; host.rename=h_rename; host.screen=h_screen; host.flush=h_flush;
    host.ms=h_ms; host.timer=h_timer; host.exit=h_exit;
    host.seek=h_seek;
    host.find_first=h_find_first; host.find_next=h_find_next; host.find_close=h_find_close;
    go1_main(&host,GO1_OPEN,0);
}
static void document(const char *s) {
    u32 n=(u32)strlen(s); memcpy(raw,s,n); assert(decode(n)); view=EDIT; notice=0; commit();
}
static void wpath(u16 *out,const char *s) {
    u32 chars[PATH_CAP],n=from_utf8(chars,s,PATH_CAP-1),i;
    for(i=0;i<n;++i) out[i]=(u16)chars[i]; out[n]=0;
}
static void put_file(const char *name,const char *data) {
    u16 p[PATH_CAP]; u32 h,n=(u32)strlen(data); wpath(p,name); h=h_create(p);
    assert(h); memcpy(disk[h-1].data,data,n); disk[h-1].size=n;
}
static void expect_file(const char *name,const char *data) {
    u16 p[PATH_CAP]; u32 h,n=(u32)strlen(data); wpath(p,name); h=h_open(p);
    assert(h && disk[h-1].size==n && !memcmp(disk[h-1].data,data,n));
}
static void key(u32 k) { go1_main(&host,GO1_PRESS|k,0); }
static void action(u32 choice) { selected=choice; menu_action(); }
static void expect_document(const char *s) {
    u32 chars[1024],n=from_utf8(chars,s,1024); assert(n==len && !memcmp(chars,doc,n*sizeof(u32)));
}
static void test_roundtrip(void) {
    static const char *const samples[]={"", "hello\r\nworld\r\n", "# Заголовок\n\nПривет, ёж! 😀\n", "a\rb\r", "\xef\xbb\xbfUTF-8\n"};
    u32 i,n;
    for(i=0;i<sizeof(samples)/sizeof(samples[0]);++i) {
        document(samples[i]); assert(encode(&n));
        assert(n==strlen(samples[i]) && !memcmp(raw,samples[i],n));
    }
    { /* UTF16, including a non-BMP codepoint and CRLF. */
        static const u8 le[]={255,254,0x1f,4,0x40,4,0x38,4,0x32,4,0x35,4,0x42,4,13,0,10,0,0x3d,0xd8,0,0xde};
        memcpy(raw,le,sizeof(le)); assert(decode(sizeof(le))); assert(encoding==UTF16LE && eol==1);
        assert(encode(&n) && n==sizeof(le) && !memcmp(raw,le,n));
        encoding=UTF16BE; assert(encode(&n)); assert(decode(n)); assert(encoding==UTF16BE && doc[len-1]==0x1f600);
    }
    { static const u8 cp[]={0xcf,0xf0,0xe8,0xe2,0xe5,0xf2,13,10};
        memcpy(raw,cp,sizeof(cp)); assert(decode(sizeof(cp))); assert(encoding==CP1251 && eol==1);
        assert(encode(&n) && n==sizeof(cp) && !memcmp(raw,cp,n));
        pos=len; assert(insert(0x1f600)); assert(!encode(&n));
        encoding=UTF8; assert(encode(&n));
    }
}
static void test_input(void) {
    document(""); input_mode=2;
    key(GO1_2); now+=100; key(GO1_2); now+=100; key(GO1_2);
    expect_document("c");
    now+=1000; go1_main(&host,GO1_TIMER,7); key(GO1_2); expect_document("ca");
    key(GO1_RIGHT); key(GO1_2); expect_document("caa");
    key(GO1_SOFT_RIGHT); expect_document("ca");
    input_mode=0; key(GO1_3); now+=100; key(GO1_3); now+=100; key(GO1_3);
    expect_document("caё");
    key(GO1_HASH); key(GO1_0); expect_document("caё\n ");
    key(GO1_STAR); assert(input_mode==1);
    key(GO1_2); expect_document("caё\n А");
    action(5); expect_document("caё\n "); action(5); expect_document("caё\n А");
}
static void test_navigation_clip_search(void) {
    document("first\nВторая строка\nlast\n"); pos=7;
    action(8); assert(clip_len==14);
    action(12); action(10); expect_document("first\nВторая строка\nlast\nВторая строка\n");
    action(5); expect_document("first\nВторая строка\nlast\n");
    query_len=from_utf8(query,"ВТОРАЯ",PATH_CAP); pos=0; find_next(0); assert(pos==6);
    pos=len; find_next(1); assert(pos==6); action(9); expect_document("first\nlast\n");
    document("abc\ndefgh\nx"); pos=2; move_vertical(1); assert(pos==6); move_vertical(1); assert(pos==11);
    action(11); assert(pos==0); action(12); assert(pos==len);
}
static void test_limits_and_failed_open(void) {
    u32 i,n;
    document("keep"); snapshot();
    raw[0]='a'; raw[1]=0; raw[2]='b'; assert(!decode(3)); expect_document("keep");
    raw[0]=255; raw[1]=254; raw[2]=0; assert(!decode(3)); expect_document("keep");
    for(i=0;i<CAP;++i) doc[i]='x'; len=pos=CAP; assert(!insert('!'));
    assert(encode(&n) && n==CAP); layout_dirty=1; layout(); assert(row_count>1000);
    erase(); assert(len==CAP-1); action(5); assert(len==CAP);
    for(i=0;i<CAP;++i) doc[i]='\n'; layout_dirty=1; layout(); assert(row_count==CAP+1);
    pos=CAP; draw();
}
static void test_save_success(void) {
    u16 dest[PATH_CAP];
    document("# Заметка\nТекст 😀\n"); dirty=1; wpath(dest,"E:\\NOTE.MD");
    put_file("E:\\NOTE.MD","old"); write_limit=3; read_limit=2;
    assert(save_file(dest)); assert(!dirty && same_path(path,dest));
    expect_file("E:\\NOTE.MD","# Заметка\nТекст 😀\n");
    assert(load_file(dest)); expect_document("# Заметка\nТекст 😀\n");
    { u32 i,count=0; for(i=0;i<16;++i) count+=disk[i].used; assert(count==1); }
}
static void test_save_failure(u32 which) {
    u16 dest[PATH_CAP];
    document("new"); dirty=1; wpath(dest,"E:\\A.TXT"); put_file("E:\\A.TXT","original");
    if(which==0) fail_write=1;
    if(which==1) fail_rename=1;
    if(which==2) fail_rename=2;
    if(which==3) corrupt_read=1;
    if(which==4) fail_rename=99;
    assert(!save_file(dest)); assert(dirty); expect_document("new");
    if(which==4) {
        expect_file("E:\\GO1E000.BAK","original"); expect_file("E:\\GO1E000.TMP","new");
        assert(!h_open(dest)); return;
    }
    expect_file("E:\\A.TXT","original");
    { u32 i,count=0; for(i=0;i<16;++i) count+=disk[i].used; assert(count==1); }
}
static void test_confirmations(void) {
    document("keep"); dirty=1;
    key(GO1_END); assert(view==ASK_DIRTY && !exit_called);
    key(GO1_SOFT_RIGHT); assert(view==EDIT && dirty && !exit_called);
    request(NEW_MD); confirm_choice=1; key(GO1_OK); assert(!len && !dirty && new_markdown);
    document("new"); dirty=1; request(QUIT); key(GO1_OK); assert(view==NAME && !exit_called);
    key(GO1_END); assert(view==EDIT && after_save==NOTHING && !exit_called);
    request(QUIT); key(GO1_OK); key(GO1_OK); assert(exit_called);
    expect_file("E:\\NOTE.MD","new");
}
static void test_failed_exit_save(void) {
    document("keep"); wpath(path,"E:\\A.TXT"); put_file("E:\\A.TXT","old"); dirty=1; fail_write=1;
    key(GO1_END); key(GO1_OK); assert(view==EDIT && after_save==NOTHING && !exit_called && dirty);
    fail_write=0; action(0); assert(view==EDIT && !exit_called); expect_file("E:\\A.TXT","keep");
}
static void test_overwrite_and_name(void) {
    put_file("E:\\NOTE.TXT","original"); document("new"); dirty=1;
    name_dialog(); submit_name(); assert(view==ASK_OVERWRITE && confirm_choice==1);
    key(GO1_OK); assert(view==NAME); expect_file("E:\\NOTE.TXT","original");
    submit_name(); key(GO1_UP); key(GO1_OK); expect_file("E:\\NOTE.TXT","new");
    name_dialog(); field_len=from_utf8(field,"../X.TXT",PATH_CAP); submit_name(); assert(view==NAME);
    field_len=from_utf8(field,"NAME.EXE",PATH_CAP); submit_name(); assert(view==NAME);
    field_len=from_utf8(field,"Русский.md",PATH_CAP); submit_name(); assert(view==EDIT);
}
static void test_browser(void) {
    u16 p[PATH_CAP]; u32 h;
    put_file("E:\\z.TXT","last"); put_file("E:\\b.md","# first"); put_file("E:\\skip.bin","binary");
    wpath(p,"E:\\Notes"); h=h_create(p); disk[h-1].directory=1;
    put_file("E:\\Notes\\Привет.MD","# Привет\n");
    document("unsaved"); dirty=1;
    request(OPEN_FILE); assert(view==ASK_DIRTY); confirm_choice=1; key(GO1_OK);
    assert(view==BROWSE && item_count==3 && items[0].directory);
    key(GO1_OK); assert(view==BROWSE && item_count==1);
    key(GO1_SOFT_RIGHT); expect_document("unsaved"); assert(dirty);
    scan(); key(GO1_OK); expect_document("# Привет\n"); assert(!dirty);
    scan(); key(GO1_LEFT); assert(item_count==3);
    key(GO1_DOWN); key(GO1_OK); expect_document("# first");
}
static void test_font_settings(void) {
    u32 size,small_rows,old_pos; u8 saved[256];
    document("Words wrap when the font grows. Русский текст для проверки переноса строк.\nNext line.");
    pos=25; old_pos=pos; assert(encode(&size) && size<sizeof(saved)); memcpy(saved,raw,size);
    action(17); assert(view==FONT_SIZE && font_choice==1);
    key(GO1_UP); key(GO1_OK); assert(font_index==0 && !dirty && pos==old_pos);
    layout(); small_rows=row_count;
    assert(h_open(settings_path));
    go1_main(&host,GO1_OPEN,0); assert(font_index==0 && editor_font==fonts[0]);
    document("Words wrap when the font grows. Русский текст для проверки переноса строк.\nNext line."); pos=old_pos;
    action(17); key(GO1_UP); key(GO1_OK); assert(font_index==2 && !dirty && pos==old_pos);
    layout(); assert(row_count>small_rows); assert(encode(&size) && !memcmp(saved,raw,size));
    view=HELP; draw(); view=MENU; selected=19; draw(); name_dialog(); draw();
    go1_main(&host,GO1_OPEN,0); assert(font_index==2);
    action(17); key(GO1_DOWN); key(GO1_SOFT_RIGHT); assert(font_index==2 && view==MENU);
    fail_write=1; action(17); key(GO1_DOWN); key(GO1_OK); assert(font_index==0);
    fail_write=0; go1_main(&host,GO1_OPEN,0); assert(font_index==2);
    { u32 h=h_open(settings_path); disk[h-1].data[5]=99; }
    go1_main(&host,GO1_OPEN,0); assert(font_index==1);
}
static void test_font_render_and_file_scroll(void) {
    u32 s,i,grey;
    for(i=0;i<13;++i) {
        char name[32]; snprintf(name,sizeof(name),"E:\\Note%02u.TXT",i); put_file(name,"Text");
    }
    for(s=0;s<3;++s) {
        editor_font=fonts[s]; screen=lcd;
        fill(0,0,176,220,BG); character(4,4,0x416,FG);
        grey=0;
        for(i=0;i<176*220;++i) if(lcd[i]!=BG && lcd[i]!=FG) ++grey;
        assert(grey>0); /* Partial coverage must survive all the way to RGB565. */
        scan(); draw(); assert(item_count==13 && lcd[43*176+175]==BLUE);
        item_selected=item_count-1; draw();
        assert(lcd[43*176+175]==0xd6b8);
        assert(lcd[(43+(visible_rows()-2)*line_height()-1)*176+175]==BLUE);
    }
}
static void expect_preview(const char *s) {
    u32 chars[2048],n=from_utf8(chars,s,2048),i;
    assert(n==read_len);
    for(i=0;i<n;++i) assert(chars[i]==(read_text[i]&R_CHAR));
}
static void test_reader_markdown(void) {
    static const char *sample="# Заголовок\n\nТекст **важный**, *курсив*, `a_b`.\n> Цитата\n- Один\n1. Два\n[Ссылка](https://x/a(b)) и ![Фото](pic.png)\n```c\n# сырой *код*\n```\n---\n\\*звёздочка и file_name\n";
    u32 i,flags=0,size; u8 before[2048];
    document(sample); wpath(path,"E:\\Readme.MD"); pos=5; dirty=1; snapshot();
    assert(encode(&size) && size<sizeof(before)); memcpy(before,raw,size);
    action(20); assert(view==READER && reader_active && read_markdown && dirty && pos==5 && undo_valid);
    expect_preview("Заголовок\n\nТекст важный, курсив, a_b.\nЦитата\n• Один\n1. Два\nСсылка и Фото\n# сырой *код*\n\n*звёздочка и file_name\n");
    for(i=0;i<read_len;++i) { flags|=read_text[i]&~R_CHAR; assert(read_source[i]<len); }
    assert((flags&R_BOLD) && (flags&R_LINK) && (flags&R_INLINE));
    key(GO1_3); assert(read_top==read_max_top()); key(GO1_1); assert(read_top==0);
    key(GO1_RIGHT); assert(read_top>0); key(GO1_9); key(GO1_HASH); assert(dirty && pos==5);
    key(GO1_STAR); assert(view==FONT_SIZE); key(GO1_DOWN); key(GO1_OK); assert(view==READER);
    key(GO1_SOFT_LEFT); key(GO1_SOFT_RIGHT); assert(view==READER);
    key(GO1_END); assert(view==ASK_DIRTY); key(GO1_SOFT_RIGHT); assert(view==READER && dirty);
    key(GO1_SOFT_RIGHT); assert(view==EDIT && !reader_active && pos==5 && undo_valid);
    assert(encode(&i) && i==size && !memcmp(raw,before,size)); expect_document(sample);
    /* Switching back after an edit must rebuild the preview. */
    pos=0; insert('X'); read_enter(); assert((read_text[0]&R_CHAR)=='X'); read_leave();
}
static void test_reader_plain_and_open(void) {
    u32 i;
    document("# Plain\n**literal** [link](url)\n  indented\n"); wpath(path,"E:\\A.TXT");
    action(20); assert(!read_markdown); expect_preview("# Plain\n**literal** [link](url)\n  indented\n");
    key(GO1_SOFT_LEFT); key(GO1_DOWN); key(GO1_OK); assert(view==BROWSE && reader_active);
    put_file("E:\\Book.md","## New book\n> Quote\n"); scan(); key(GO1_OK);
    assert(view==READER && read_markdown); expect_preview("New book\nQuote\n");
    key(GO1_SOFT_RIGHT); assert(view==EDIT); expect_document("## New book\n> Quote\n");
    document(""); path[0]=0; new_markdown=1; read_enter(); assert(read_count==1 && !read_len); draw();
    read_leave();
    for(i=0;i<CAP;++i) doc[i]='\n'; len=CAP; pos=0;
    read_enter(); assert(read_len==CAP && read_count==CAP+1); key(GO1_3); draw();
    assert(read_top==read_max_top()); read_leave();
    for(i=0;i<CAP;++i) doc[i]='[';
    read_enter(); assert(read_len==CAP); read_leave();
    document("*unmatched [label](broken `code\n~~~~\n# literal\n~~~\n~~~~\n");
    read_enter(); expect_preview("*unmatched [label](broken `code\n# literal\n~~~\n");
}
static u32 large_file(const char *name) {
    u16 p[PATH_CAP]; wpath(p,name); return h_create(p);
}
static void finish_stream_job(void) {
    u32 ticks=0;
    while(stream_job) { stream_tick(); assert(++ticks<1000); }
}
static void test_stream_text(void) {
    u32 h=large_file("E:\\Big.txt"),i,total=0,previous=0,writes;
    u16 p[PATH_CAP];
    for(i=0;i<50000;++i) disk[h-1].data[i]=i%71==70?'\n':(u8)('a'+i%26);
    disk[h-1].size=50000; wpath(p,"E:\\Big.txt");
    assert(load_file(p) && stream_active && reader_active && len<=STREAM_CHARS);
    do {
        for(i=0;i<len;++i) assert(doc[i]==disk[h-1].data[total+i]);
        total+=len;
        if(stream_next.offset>=stream_size) break;
        previous=stream_current.number; stream_forward(); assert(stream_current.number==previous+1);
    } while(1);
    assert(total==50000 && stream_percent()!=0);
    stream_backward(); finish_stream_job(); assert(stream_current.number==previous && read_top==read_max_top());
    stream_home(); assert(!stream_current.number && !read_top);
    stream_end(); finish_stream_job(); assert(stream_next.offset==50000 && stream_percent()==100);
    writes=write_calls; assert(!save_file(p) && write_calls==writes);
    key(GO1_SOFT_RIGHT); assert(!stream_active && !reader_active && view==EDIT && !len && !dirty);
}
static void test_stream_encodings(void) {
    static const u8 utf8[]={0xd0,0x90,0xf0,0x9f,0x98,0x80,13,10};
    static const u8 le[]={0x10,4,0x3d,0xd8,0,0xde,13,0,10,0};
    static const u8 be[]={4,0x10,0xd8,0x3d,0xde,0,0,13,0,10};
    static const u8 cp[]={0xc0,13,10};
    const u8 *samples[]={utf8,le,be,cp};
    u32 sizes[]={sizeof(utf8),sizeof(le),sizeof(be),sizeof(cp)};
    u32 s,h=large_file("E:\\Book.txt"),i,j,total;
    u16 p[PATH_CAP]; wpath(p,"E:\\Book.txt");
    for(s=0;s<4;++s) {
        u32 at=0,repeats=s==3?50000:20000;
        if(s==1 || s==2) { disk[h-1].data[at++]=(u8)(s==1?255:254); disk[h-1].data[at++]=(u8)(s==1?254:255); }
        for(i=0;i<repeats;++i) for(j=0;j<sizes[s];++j) disk[h-1].data[at++]=samples[s][j];
        disk[h-1].size=at; read_limit=3; total=0;
        assert(load_file(p) && stream_active && encoding==s);
        do {
            for(i=0;i<len;++i) {
                u32 want=s==3?(total%2?10:0x410):total%3==0?0x410:total%3==1?0x1f600:10;
                assert(doc[i]==want); ++total;
            }
            if(stream_next.offset>=stream_size) break;
            stream_forward();
        } while(1);
        assert(total==repeats*(s==3?2u:3u));
        stream_home(); assert(!stream_current.number); stream_close(); reader_active=0;
    }
}
static void test_stream_markdown_and_errors(void) {
    u32 h=large_file("E:\\Book.md"),i,at=0,old_offset,old_len,writes;
    u16 p[PATH_CAP]; u32 before[STREAM_CHARS];
    memcpy(disk[h-1].data,"```\n",4); at=4;
    for(i=0;i<12000;++i) { memcpy(disk[h-1].data+at,"*literal*\n",10); at+=10; }
    memcpy(disk[h-1].data+at,"```\n# End\n",10); at+=10; disk[h-1].size=at;
    wpath(p,"E:\\Book.md"); assert(load_file(p) && stream_active && read_markdown);
    stream_forward(); assert(stream_context_fence=='`' && (read_text[0]&R_CHAR)=='*' && (read_text[0]>>28)==R_CODE);
    old_offset=stream_current.offset; old_len=len; memcpy(before,doc,len*sizeof(u32));
    fail_read_at=stream_next.offset+700; writes=write_calls; stream_forward();
    assert(stream_current.offset==old_offset && len==old_len && !memcmp(before,doc,len*sizeof(u32)) && write_calls==writes);
    fail_read_at=GO1_ERROR;
    stream_end(); finish_stream_job(); assert((read_text[read_len-2]&R_CHAR)=='d' && (read_text[read_len-2]>>28)==R_HEADING);
    stream_backward(); finish_stream_job(); assert((read_text[0]>>28)==R_CODE);
    stream_close(); reader_active=0;
    /* A very long single line, split across windows and UTF-8 byte buffers. */
    for(i=0;i<50000;++i) { disk[h-1].data[i*4]=0xf0; disk[h-1].data[i*4+1]=0x9f; disk[h-1].data[i*4+2]=0x98; disk[h-1].data[i*4+3]=0x80; }
    disk[h-1].size=200000; assert(load_file(p)); at=0;
    do { for(i=0;i<len;++i) assert(doc[i]==0x1f600); at+=len; if(stream_next.offset==stream_size) break; stream_forward(); } while(1);
    assert(at==50000);
}
static void test_stream_sparse_index(void) {
    u32 h=large_file("E:\\Huge.txt"),i; u16 p[PATH_CAP];
    for(i=0;i<HOST_CAP;++i) disk[h-1].data[i]=i%2?'\n':'x'; disk[h-1].size=HOST_CAP;
    wpath(p,"E:\\Huge.txt"); assert(load_file(p)); stream_end(); assert(stream_job);
    finish_stream_job(); assert(stream_last>=500 && stream_stride>1 && stream_point_count<=STREAM_POINTS && stream_percent()==100);
    stream_seek_chunk(333,1); finish_stream_job(); assert(stream_current.number==333);
    assert(doc[0]=='x' && doc[1]=='\n');
    stream_home(); assert(!stream_current.number); stream_seek_chunk(301,0); assert(stream_job); key(GO1_SOFT_RIGHT);
    assert(!stream_job && stream_active); /* First press cancels a long seek. */
    key(GO1_SOFT_RIGHT); assert(!stream_active);
}
static void test_stream_encoding_choice(void) {
    u32 h=large_file("E:\\Mixed.txt"),i; u16 p[PATH_CAP];
    for(i=0;i<150000;++i) disk[h-1].data[i]=i%80==79?'\n':i<5000?'a':0xc0;
    disk[h-1].size=150000; wpath(p,"E:\\Mixed.txt");
    assert(load_file(p) && stream_encoding==UTF8); stream_forward();
    assert(stream_current.number==0); /* The invalid next window stays uncommitted. */
    key(GO1_SOFT_LEFT); selected=7; key(GO1_OK); assert(view==DISK_ENCODING);
    key(GO1_UP); key(GO1_OK); assert(view==READER && stream_encoding==CP1251 && !stream_current.number);
    stream_forward(); assert(stream_current.number==1 && encoding==CP1251);
    for(i=0;i<len && doc[i]!=0x410;++i) {} assert(i<len);
    key(GO1_STAR); key(GO1_DOWN); key(GO1_OK); assert(view==READER && stream_current.number==1);
    stream_close(); reader_active=0;
    /* The initial probe ends inside a four-byte UTF-8 character. */
    memcpy(disk[h-1].data,"abc",3);
    for(i=3;i<160003;i+=8) { static const u8 unit[]={0xd0,0x90,0xf0,0x9f,0x98,0x80,13,10}; memcpy(disk[h-1].data+i,unit,8); }
    disk[h-1].size=160003; assert(load_file(p) && stream_encoding==UTF8 && doc[3]==0x410 && doc[4]==0x1f600);
}
static void ppm(const char *name) {
    FILE *f=fopen(name,"wb"); u32 i; assert(f);
    fprintf(f,"P6\n176 220\n255\n");
    for(i=0;i<176*220;++i) { u16 c=lcd[i]; u8 rgb[3]={(u8)(((c>>11)&31)*255/31),(u8)(((c>>5)&63)*255/63),(u8)((c&31)*255/31)}; fwrite(rgb,1,3,f); }
    fclose(f);
}
int main(int argc,char **argv) {
    assert(argc>=2); init();
    if(!strcmp(argv[1],"roundtrip")) test_roundtrip();
    else if(!strcmp(argv[1],"input")) test_input();
    else if(!strcmp(argv[1],"navigation")) test_navigation_clip_search();
    else if(!strcmp(argv[1],"limits")) test_limits_and_failed_open();
    else if(!strcmp(argv[1],"save")) test_save_success();
    else if(!strncmp(argv[1],"failure",7)) test_save_failure((u32)(argv[1][7]-'0'));
    else if(!strcmp(argv[1],"confirm")) test_confirmations();
    else if(!strcmp(argv[1],"failed_exit")) test_failed_exit_save();
    else if(!strcmp(argv[1],"overwrite")) test_overwrite_and_name();
    else if(!strcmp(argv[1],"browser")) test_browser();
    else if(!strcmp(argv[1],"fonts")) test_font_settings();
    else if(!strcmp(argv[1],"font_render")) test_font_render_and_file_scroll();
    else if(!strcmp(argv[1],"reader_md")) test_reader_markdown();
    else if(!strcmp(argv[1],"reader_txt")) test_reader_plain_and_open();
    else if(!strcmp(argv[1],"stream_txt")) test_stream_text();
    else if(!strcmp(argv[1],"stream_enc")) test_stream_encodings();
    else if(!strcmp(argv[1],"stream_md")) test_stream_markdown_and_errors();
    else if(!strcmp(argv[1],"stream_index")) test_stream_sparse_index();
    else if(!strcmp(argv[1],"stream_choice")) test_stream_encoding_choice();
    else if(!strcmp(argv[1],"render")) {
        assert(argc>=3); document("# Заметки\n\nТекстовый редактор для B220.\n\n- TXT и Markdown\n- Русский ввод\n- Поиск и отмена\n\nСписок дел:\n[ ] Написать заметку\n[x] Сохранить на карту\n");
        wpath(path,"E:\\Заметки.md"); pos=43; dirty=1;
        if(argc>4) { font_index=(u32)atoi(argv[4]); assert(font_index<3); editor_font=fonts[font_index]; layout_dirty=1; }
        if(argc>3) {
            if(!strcmp(argv[3],"menu")) { view=MENU; selected=1; }
            if(!strcmp(argv[3],"name")) name_dialog();
            if(!strcmp(argv[3],"confirm")) request(QUIT);
            if(!strcmp(argv[3],"help")) { view=HELP; help_page=0; }
            if(!strcmp(argv[3],"font")) { view=FONT_SIZE; font_choice=font_index; }
            if(!strcmp(argv[3],"reader")) {
                document("# Режим чтения\n\nЗаметки в **Markdown**.\n\n> Важная мысль\n\n- Первый пункт\n- Второй пункт\n\n[Ссылка](https://example.org)\n\n```\nprint('Hello')\n```\n---\nКонец.\n");
                read_enter();
                if(argc>5) { read_scroll(atoi(argv[5])); }
            }
            if(!strcmp(argv[3],"stream")) {
                static const char unit[]="## Глава\n\nБольшой Markdown читается частями с карты памяти.\n\n> Цитата\n\n- Первый пункт\n- Второй пункт\n\n```\ncode()\n```\n\n";
                u32 h=large_file("E:\\Book.md"),i,at=0; u16 p[PATH_CAP];
                for(i=0;i<1500;++i) { memcpy(disk[h-1].data+at,unit,sizeof(unit)-1); at+=sizeof(unit)-1; }
                disk[h-1].size=at; wpath(p,"E:\\Book.md"); assert(load_file(p)); notice=0;
                if(argc>5 && atoi(argv[5])) { stream_end(); finish_stream_job(); }
            }
            if(!strcmp(argv[3],"browser")) {
                u32 i;
                put_file("E:\\Заметки.md","# Test"); put_file("E:\\TODO.TXT","Test");
                for(i=0;i<11;++i) { char name[32]; snprintf(name,sizeof(name),"E:\\Note%02u.TXT",i); put_file(name,"Text"); }
                scan();
            }
        }
        if(argc>2) { draw(); ppm(argv[2]); }
    } else return 2;
    puts("OK"); return 0;
}
