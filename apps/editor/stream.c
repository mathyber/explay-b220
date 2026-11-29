/* Bounded-memory reader for large card files. One 4K-8K character window;
   sparse checkpoints preserve Markdown state without indexing the whole book.
   Long seeks run a few windows per timer message and can be cancelled. */
#define STREAM_TARGET 4096
#define STREAM_CHARS 8192
#define STREAM_POINTS 256
#define STREAM_RECENT 32
typedef struct { u32 number,offset,fence,run,carry; } StreamPoint;
static StreamPoint stream_current,stream_next,stream_points[STREAM_POINTS],stream_recent[STREAM_RECENT];
static u32 stream_file,stream_size,stream_encoding,stream_last;
static u32 stream_point_count,stream_stride,stream_recent_count,stream_recent_at;
static u32 stream_target,stream_align_end;
static u8 stream_buffer[1024],stream_probe[4096];
static u32 input_file,input_size,input_offset,input_at,input_len;
static int input_error;
static void stream_copy(StreamPoint *to,const StreamPoint *from) {
    /* Explicit fields: compiler-rt's aggregate memcpy is unsafe on ARMv4T. */
    to->number=from->number; to->offset=from->offset; to->fence=from->fence;
    to->run=from->run; to->carry=from->carry;
}

static int stream_byte(u32 *out) {
    if(input_offset>=input_size) return 0;
    if(input_at==input_len) {
        u32 want=input_size-input_offset;
        if(want>sizeof(stream_buffer)) want=sizeof(stream_buffer);
        input_len=api->read(input_file,stream_buffer,want); input_at=0;
        if(!input_len || input_len>want) { input_error=1; return -1; }
    }
    *out=stream_buffer[input_at++]; ++input_offset; return 1;
}
static int stream_codepoint(u32 enc,u32 *out) {
    u32 a,b,c,n,min=0;
    int result=stream_byte(&a);
    if(result<=0) return result;
    if(enc==CP1251) { *out=a<128?a:cp1251[a-128]; return *out?1:-1; }
    if(enc==UTF16LE || enc==UTF16BE) {
        if(stream_byte(&b)!=1) return -1;
        c=enc==UTF16LE?a|(b<<8):(a<<8)|b;
        if(c>=0xd800 && c<=0xdbff) {
            if(stream_byte(&a)!=1 || stream_byte(&b)!=1) return -1;
            a=enc==UTF16LE?a|(b<<8):(a<<8)|b;
            if(a<0xdc00 || a>0xdfff) return -1;
            c=0x10000+((c-0xd800)<<10)+a-0xdc00;
        } else if(c>=0xdc00 && c<=0xdfff) return -1;
        *out=c; return 1;
    }
    if(a<128) { *out=a; return 1; }
    if(a>=0xc2 && a<=0xdf) { n=1; min=128; c=a&31; }
    else if(a>=0xe0 && a<=0xef) { n=2; min=2048; c=a&15; }
    else if(a>=0xf0 && a<=0xf4) { n=3; min=65536; c=a&7; }
    else return -1;
    while(n--) {
        if(stream_byte(&b)!=1 || (b&0xc0)!=0x80) return -1;
        c=(c<<6)|(b&63);
    }
    if(c<min || c>0x10ffff || (c>=0xd800 && c<=0xdfff)) return -1;
    *out=c; return 1;
}
/* Stage in undo, then commit only a complete valid window. */
static int stream_decode(u32 h,u32 size,u32 enc,const StreamPoint *point,u32 *count,u32 *end,u32 *skip_lf) {
    u32 n=0,c=0,previous_cr=!!(point->carry&2);
    input_file=h; input_size=size; input_offset=point->offset; input_at=input_len=0; input_error=0;
    if(api->seek(h,point->offset)) { notice="Не удалось перейти в файле"; return -1; }
    undo_valid=0;
    while(n<STREAM_CHARS) {
        int result=stream_codepoint(enc,&c);
        if(!result) break;
        if(result<0 || !c || (c<32 && c!='\t' && c!='\r' && c!='\n')) {
            notice=input_error?"Ошибка чтения карты":"Неверная кодировка / не текст";
            return -1;
        }
        if(previous_cr && c=='\n') { previous_cr=0; continue; }
        previous_cr=c=='\r';
        if(c=='\r') c='\n';
        undo[n++]=c;
        if(n>=STREAM_TARGET && c=='\n') break;
    }
    *count=n; *end=input_offset; *skip_lf=previous_cr;
    return n?1:0;
}
static void stream_remember(const StreamPoint *point) {
    u32 i;
    for(i=0;i<stream_recent_count;++i) if(stream_recent[i].number==point->number) break;
    if(i==stream_recent_count) {
        i=stream_recent_at; stream_recent_at=(stream_recent_at+1)%STREAM_RECENT;
        if(stream_recent_count<STREAM_RECENT) ++stream_recent_count;
    }
    stream_copy(&stream_recent[i],point);
    if(stream_point_count && point->number<=stream_points[stream_point_count-1].number) return;
    if(point->number%stream_stride) return;
    if(stream_point_count==STREAM_POINTS) {
        for(i=0;i<STREAM_POINTS/2;++i) stream_copy(&stream_points[i],&stream_points[i*2]);
        stream_point_count=STREAM_POINTS/2; stream_stride*=2;
        if(point->number%stream_stride) return;
    }
    stream_copy(&stream_points[stream_point_count++],point);
}
static void stream_commit(const StreamPoint *point,u32 count,u32 end,u32 skip_lf) {
    u32 *swap=doc;
    doc=undo; undo=swap; len=count; pos=top=0; dirty=undo_valid=0; layout_dirty=1;
    encoding=stream_encoding;
    stream_copy(&stream_current,point);
    stream_context_fence=point->fence; stream_context_run=point->run; stream_context_carry=point->carry;
    read_build(0);
    stream_next.number=point->number+1; stream_next.offset=end;
    stream_next.fence=read_final_fence; stream_next.run=read_final_run;
    stream_next.carry=(skip_lf?2u:0u)|((count && doc[count-1]!='\n')?1u|(read_final_style<<4):0u);
    stream_remember(point);
    if(end>=stream_size) stream_last=point->number;
    read_top=0;
}
static int stream_load(const StreamPoint *point) {
    StreamPoint copy;
    u32 count,end,skip_lf;
    int result;
    stream_copy(&copy,point);
    result=stream_decode(stream_file,stream_size,stream_encoding,&copy,&count,&end,&skip_lf);
    if(result>0) stream_commit(&copy,count,end,skip_lf);
    else if(!result) { stream_last=stream_current.number; stream_next.offset=stream_size; }
    return result;
}
static void stream_close(void) {
    if(stream_active) api->close(stream_file);
    stream_active=stream_job=0; stream_file=0;
}
static int stream_open(const u16 *name) {
    StreamPoint first;
    u32 h=api->open_wide(name),size,got=0,enc=UTF8,start=0,count,end,skip_lf;
    if(!h) { notice="Файл не открывается"; return 0; }
    size=api->file_size(h);
    if(size==GO1_ERROR) { api->close(h); notice="Ошибка размера файла"; return 0; }
    while(got<sizeof(stream_probe) && got<size) {
        u32 want=size-got,n;
        if(want>sizeof(stream_probe)-got) want=sizeof(stream_probe)-got;
        n=api->read(h,stream_probe+got,want);
        if(!n || n>want) { api->close(h); notice="Ошибка чтения карты"; return 0; }
        got+=n;
    }
    if(got>=2 && stream_probe[0]==255 && stream_probe[1]==254) { enc=UTF16LE; start=2; }
    else if(got>=2 && stream_probe[0]==254 && stream_probe[1]==255) { enc=UTF16BE; start=2; }
    else if(got>=3 && stream_probe[0]==239 && stream_probe[1]==187 && stream_probe[2]==191) start=3;
    else {
        u32 at=0,c;
        while(at<got) {
            u32 begin=at;
            if(utf8_next(stream_probe,got,&at,&c)<0) {
                u32 lead=stream_probe[begin],need=lead>=0xc2 && lead<=0xdf?2:lead>=0xe0 && lead<=0xef?3:lead>=0xf0 && lead<=0xf4?4:0,j;
                if(need && got-begin<need) {
                    for(j=begin+1;j<got && (stream_probe[j]&0xc0)==0x80;++j) {}
                    if(j==got) break; /* The probe may end inside a UTF-8 character. */
                }
                enc=CP1251; break;
            }
        }
    }
    first.number=0; first.offset=start; first.fence=first.run=first.carry=0;
    if(stream_decode(h,size,enc,&first,&count,&end,&skip_lf)<0) { api->close(h); return 0; }
    stream_close();
    stream_file=h; stream_size=size; stream_encoding=enc; stream_last=GO1_ERROR;
    stream_point_count=stream_recent_count=stream_recent_at=0; stream_stride=1;
    stream_active=reader_active=1; wide_copy(path,name);
    stream_commit(&first,count,end,skip_lf); view=READER;
    notice="Большой файл: чтение частями"; return 1;
}
static void stream_best(u32 target,StreamPoint *best) {
    u32 i; stream_copy(best,&stream_points[0]);
    for(i=0;i<stream_point_count;++i) if(stream_points[i].number<=target && stream_points[i].number>=best->number) stream_copy(best,&stream_points[i]);
    for(i=0;i<stream_recent_count;++i) if(stream_recent[i].number<=target && stream_recent[i].number>=best->number) stream_copy(best,&stream_recent[i]);
}
static void stream_tick(void) {
    u32 budget=4;
    while(stream_job && budget--) {
        if(stream_target!=GO1_ERROR && stream_current.number>=stream_target) {
            stream_job=0; read_top=stream_align_end?read_max_top():0; notice=0; break;
        }
        if(stream_next.offset>=stream_size) {
            stream_last=stream_current.number; stream_job=0; read_top=read_max_top(); notice=0; break;
        }
        {
            int result=stream_load(&stream_next);
            if(result<=0) { stream_job=0; read_top=read_max_top(); if(!result) notice=0; break; }
        }
    }
}
static void stream_seek_chunk(u32 target,u32 align_end) {
    StreamPoint point;
    stream_best(target,&point);
    stream_job=0;
    if(stream_current.number!=point.number && stream_load(&point)<0) return;
    stream_target=target; stream_align_end=align_end;
    if(target!=GO1_ERROR && point.number==target) { read_top=align_end?read_max_top():0; notice=0; return; }
    stream_job=1; notice="Переход... справа: отмена";
}
static void stream_forward(void) {
    stream_job=0;
    if(stream_next.offset>=stream_size) { notice="Конец файла"; return; }
    notice=0;
    if(!stream_load(&stream_next)) notice="Конец файла";
}
static void stream_backward(void) {
    if(!stream_current.number) { notice="Начало файла"; return; }
    stream_seek_chunk(stream_current.number-1,1);
}
static void stream_home(void) { stream_seek_chunk(0,0); }
static void stream_end(void) { stream_seek_chunk(stream_last,1); }
static u32 stream_position(void) {
    if(stream_next.offset>=stream_size && read_top==read_max_top()) return stream_size;
    return stream_current.offset+(stream_next.offset-stream_current.offset)/read_count*read_top;
}
static u32 stream_percent(void) {
    u32 at=stream_position();
    return at>=stream_size?100:at/(stream_size/100+1);
}
static void stream_bar(void) {
    u32 unit=stream_size/1000+1,start=stream_position()/unit;
    u32 visible=(stream_next.offset-stream_current.offset)/unit*read_visible()/read_count;
    if(!visible) visible=1;
    if(visible>999) visible=999;
    if(start>1000-visible) start=1000-visible;
    scrollbar(22,read_visible()*read_height(),1000,visible,start);
}
static void stream_leave(void) {
    stream_close(); reader_active=0;
    len=pos=top=dirty=undo_valid=new_markdown=0; path[0]=0; layout_dirty=1;
    encoding=UTF8; bom=eol=0;
    view=EDIT; notice="Файл закрыт";
}
static int stream_change_encoding(u32 enc) {
    StreamPoint first; u32 count,end,skip_lf;
    stream_copy(&first,&stream_points[0]);
    if(stream_decode(stream_file,stream_size,enc,&first,&count,&end,&skip_lf)<0) return 0;
    stream_encoding=enc; stream_last=GO1_ERROR; stream_job=0;
    stream_point_count=stream_recent_count=stream_recent_at=0; stream_stride=1;
    stream_commit(&first,count,end,skip_lf); notice="Кодировка изменена"; return 1;
}
