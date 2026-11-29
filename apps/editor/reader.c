/* Read-only TXT / Markdown view. Included by editor.c, shares font and document.
   The preview is separate from doc/undo: no formatting ever changes the file. */
#define R_CHAR 0x1fffffu
#define R_INLINE (1u<<24)
#define R_BOLD (2u<<24)
#define R_LINK (4u<<24)
#define R_BLOCK(n) ((u32)(n)<<28)
enum { R_TEXT, R_HEADING, R_QUOTE, R_CODE, R_RULE, R_LIST };
static u32 read_text[CAP],read_len,read_count,read_top,read_markdown;
static u16 read_source[CAP],read_rows[CAP+2];
static u32 read_budget;
static u32 read_final_fence,read_final_run,read_final_style;

static u32 read_height(void) { return line_height()+3; }
static u32 read_visible(void) { return 164/read_height(); }
static u32 read_max_top(void) { return read_count>read_visible()?read_count-read_visible():0; }
static int read_space(u32 c) { return c==' ' || c=='\t'; }
static void read_put(u32 c,u32 source,u32 style) {
    if(read_len<CAP) { read_text[read_len]=c|style; read_source[read_len++]=(u16)source; }
}
static u32 read_close(u32 start,u32 end,u32 c,u32 run) {
    u32 i,j;
    for(i=start;i+run<=end && read_budget;++i) {
        --read_budget;
        if(doc[i]=='\\' && i+1<end) { ++i; continue; }
        for(j=0;j<run && doc[i+j]==c;++j) {}
        if(j==run) return i;
    }
    return end;
}
static void read_inline(u32 start,u32 end,u32 style,u32 depth) {
    u32 i=start;
    while(i<end) {
        u32 c=doc[i],close,run;
        if(c=='\\' && i+1<end && ((doc[i+1]>='!' && doc[i+1]<='/') || (doc[i+1]>=':' && doc[i+1]<='@') || (doc[i+1]>='[' && doc[i+1]<='`') || (doc[i+1]>='{' && doc[i+1]<='~'))) {
            read_put(doc[i+1],i+1,style); i+=2; continue;
        }
        if(depth<4 && (c=='*' || c=='_' || c=='`')) {
            run=(c!='`' && i+1<end && doc[i+1]==c)?2:1;
            /* Underscores inside words remain literal. */
            if(c=='_' && i>start && !read_space(doc[i-1]) && doc[i-1]!='(') {
                read_put(c,i++,style); continue;
            }
            close=read_close(i+run,end,c,run);
            if(close>i+run && close<end) {
                if(c=='`') {
                    u32 j; for(j=i+1;j<close;++j) read_put(doc[j],j,style|R_INLINE);
                } else read_inline(i+run,close,style|R_BOLD,depth+1);
                i=close+run; continue;
            }
        }
        if(depth<4 && (c=='[' || (c=='!' && i+1<end && doc[i+1]=='['))) {
            u32 label=i+(c=='!'?2:1),finish;
            close=read_close(label,end,']',1);
            if(close+1<end && doc[close+1]=='(') {
                u32 nesting=1;
                for(finish=close+2;finish<end && read_budget;++finish) {
                    --read_budget;
                    if(doc[finish]=='\\' && finish+1<end) { ++finish; continue; }
                    if(doc[finish]=='(') ++nesting;
                    if(doc[finish]==')' && --nesting==0) break;
                }
                if(finish<end && !nesting) {
                    read_inline(label,close,style|(c=='!'?R_BOLD:R_LINK),depth+1);
                    i=finish+1; continue;
                }
            }
        }
        read_put(c,i++,style);
    }
}
static u32 read_indent(u32 type) { return type==R_QUOTE || type==R_LIST?10:type==R_CODE?5:0; }
static void read_wrap(void) {
    u32 i=0,x=0,last_break=0;
    read_count=1; read_rows[0]=0;
    while(i<read_len) {
        u32 c=read_text[i]&R_CHAR;
        if(c=='\n') { read_rows[read_count++]=(u16)(i+1); x=last_break=0; }
        else {
            u32 w=width(c),limit=164-read_indent(read_text[i]>>28);
            if(x+w>limit && x) {
                u32 next=last_break>read_rows[read_count-1]?last_break:i;
                read_rows[read_count++]=(u16)next; x=last_break=0; i=next; continue;
            }
            x+=w;
            if(read_space(c)) last_break=i+1;
        }
        ++i;
    }
    read_rows[read_count]=(u16)read_len;
    if(read_top>read_max_top()) read_top=read_max_top();
}
static void read_locate(u32 source) {
    u32 i=0,r=0;
    while(i<read_len && read_source[i]<source) ++i;
    while(r+1<read_count && read_rows[r+1]<=i) ++r;
    read_top=r>read_max_top()?read_max_top():r;
}
static void read_build(u32 anchor) {
    u32 at=0,fence=stream_active?stream_context_fence:0,fence_run=stream_active?stream_context_run:0,n=wide_len(path);
    read_markdown=(n>=3 && path[n-3]=='.' && lower(path[n-2])=='m' && lower(path[n-1])=='d') || (!path[0] && new_markdown);
    read_len=0; read_budget=CAP*8;
    read_final_style=0;
    while(at<len) {
        u32 end=at,start=at,style=0,j,indent=0,run;
        while(end<len && doc[end]!='\n') ++end;
        while(start<end && doc[start]==' ' && indent<3) { ++start; ++indent; }
        if(!read_markdown) start=at;
        else {
            if(at==0 && stream_active && (stream_context_carry&1)) {
                start=at; style=R_BLOCK((stream_context_carry>>4)&15);
                goto render_line;
            }
            if(start<end && (doc[start]=='`' || doc[start]=='~')) {
                u32 marker=doc[start],tail;
                for(j=start;j<end && doc[j]==marker;++j) {}
                run=j-start; tail=j;
                while(tail<end && read_space(doc[tail])) ++tail;
                if(run>=3 && (!fence || (marker==fence && run>=fence_run && tail==end))) {
                    if(fence) fence=0; else { fence=marker; fence_run=run; }
                    at=end+(end<len?1:0); continue;
                }
            }
            if(fence) { style=R_BLOCK(R_CODE); start=at; }
            else {
                u32 marks=0,marker=start<end?doc[start]:0;
                if(marker=='-' || marker=='*' || marker=='_') {
                    for(j=start;j<end && (doc[j]==marker || read_space(doc[j]));++j) if(doc[j]==marker) ++marks;
                    if(j==end && marks>=3) style=R_BLOCK(R_RULE);
                }
                if(!style && start<end && doc[start]=='#') {
                    j=start; while(j<end && doc[j]=='#') ++j;
                    if(j-start<=6 && (j==end || read_space(doc[j]))) {
                        style=R_BLOCK(R_HEADING); start=j;
                        while(start<end && read_space(doc[start])) ++start;
                    }
                }
                if(!style && start<end && doc[start]=='>') {
                    style=R_BLOCK(R_QUOTE);
                    do { ++start; if(start<end && doc[start]==' ') ++start; } while(start<end && doc[start]=='>');
                }
                if(!style && start+1<end && (doc[start]=='-' || doc[start]=='*' || doc[start]=='+') && read_space(doc[start+1])) {
                    style=R_BLOCK(R_LIST); read_put(0x2022,start,style); read_put(' ',start+1,style); start+=2;
                }
                if(!style && start<end && doc[start]>='0' && doc[start]<='9') {
                    for(j=start;j<end && doc[j]>='0' && doc[j]<='9';++j) {}
                    if(j+1<end && (doc[j]=='.' || doc[j]==')') && read_space(doc[j+1])) style=R_BLOCK(R_LIST);
                }
                if(style==R_BLOCK(R_RULE)) start=end;
            }
        }
render_line:
        read_final_style=style>>28;
        if(read_markdown && style!=R_BLOCK(R_CODE)) read_inline(start,end,style,0);
        else for(j=start;j<end;++j) read_put(doc[j],j,style);
        if(end<len) read_put('\n',end,style);
        else if(start==end && style==R_BLOCK(R_RULE)) read_put(' ',at,style);
        at=end+(end<len?1:0);
    }
    read_final_fence=fence; read_final_run=fence_run;
    read_wrap(); read_locate(anchor);
}
static void read_enter(void) { commit(); reader_active=1; read_build(pos); view=READER; notice=0; }
static void read_leave(void) {
    if(stream_active) { stream_leave(); return; }
    reader_active=0; view=EDIT; notice=0;
}
static void read_scroll(int delta) {
    int target=(int)read_top+delta;
    if(stream_active && target<0 && read_top==0) { stream_backward(); return; }
    if(stream_active && target>(int)read_max_top() && read_top==read_max_top()) { stream_forward(); return; }
    if(target<0) target=0;
    if(target>(int)read_max_top()) target=(int)read_max_top();
    read_top=(u32)target;
}
static void read_draw(void) {
    u32 r,i;
    if(path[0]) {
        u32 base=0;
        for(i=0;path[i];++i) if(path[i]=='\\') base=i+1;
        wide_text(4,1,path+base,WHITE);
    } else text(4,1,read_markdown?"Чтение Markdown":"Чтение TXT",WHITE);
    if(dirty) { fill(158,0,18,19,BLUE); text(162,1,"*",WHITE); }
    for(r=read_top;r<read_count && r<read_top+read_visible();++r) {
        u32 start=read_rows[r],end=r+1<read_count?read_rows[r+1]:read_len;
        u32 type=start<read_len?read_text[start]>>28:0;
        int y=22+(int)(r-read_top)*(int)read_height(),x=4+(int)read_indent(type);
        if(type==R_HEADING) fill(2,y,170,(int)read_height(),0xd6fb);
        if(type==R_QUOTE) fill(5,y,2,(int)read_height(),0x9cf3);
        if(type==R_CODE) fill(2,y,170,(int)read_height(),0xded8);
        if(type==R_RULE) { fill(4,y+(int)read_height()/2,164,1,0x9cf3); continue; }
        for(i=start;i<end;++i) {
            u32 c=read_text[i]&R_CHAR,flags=read_text[i]&0x0f000000,w=width(c);
            u16 color=type==R_HEADING || (flags&(R_BOLD|R_LINK))?BLUE:type==R_QUOTE?MUTED:FG;
            if(c=='\n') break;
            if(flags&R_INLINE) fill(x,y,(int)w,(int)read_height(),0xded8);
            character(x,y,c,color);
            if(flags&R_LINK) fill(x,y+editor_font[3],(int)w,1,BLUE);
            x+=(int)w;
        }
    }
    if(stream_active) stream_bar();
    else scrollbar(22,read_visible()*read_height(),read_count,read_visible(),read_top);
    text(4,186,read_markdown?"Чтение MD":"Чтение TXT",MUTED);
    number(124,186,stream_active?stream_percent():read_max_top()?read_top*100/read_max_top():100,MUTED); text(150,186,"%",MUTED);
    text(4,footer_y(),"Меню",WHITE); right_text(footer_y(),stream_active?"Закрыть":"Правка",WHITE);
}
