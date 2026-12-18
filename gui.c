#include "common.h"
#include <GL/freeglut.h>
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Only the GUI child owns these local callback variables. No shared globals here. */
typedef struct { float r, g, b; } Color;
typedef struct { float x, y, w, h; uint64_t ticket; int action; } Hit;
static const Color background = {0.94f,0.95f,0.97f}, white = {1,1,1};
static const Color ink = {0.13f,0.19f,0.26f}, muted = {0.40f,0.45f,0.51f};
static const Color blue = {0.15f,0.38f,0.65f}, green = {0.16f,0.48f,0.35f};
static const Color amber = {0.62f,0.40f,0.12f}, red = {0.69f,0.24f,0.24f};
static const Color pale_blue = {0.90f,0.94f,0.99f}, line_color = {0.84f,0.87f,0.90f};
static Ipc *gui_ipc;
static const Config *gui_cfg;
static Shared frame;
static int width = 1320, height = 940, window_id;
static int waiting_page, history_page, baby_page;
static uint64_t selected_ticket;
static Hit hits[FAMILY_SLOTS + HISTORY_SIZE + MAX_COUNTERS + 12];
static int hit_count, waiting_pages = 1, history_pages = 1, baby_pages = 1;
static bool closing;

static void color(Color value) { glColor3f(value.r, value.g, value.b); }
static void rectangle(float x, float y, float w, float h, Color value)
{
    color(value);
    glBegin(GL_QUADS);
    glVertex2f(x,y); glVertex2f(x+w,y); glVertex2f(x+w,y+h); glVertex2f(x,y+h);
    glEnd();
}
static void circle(float x, float y, float radius, Color value)
{
    color(value);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(x,y);
    for (int i = 0; i <= 20; ++i) {
        double angle = 6.283185307179586 * i / 20.0;
        glVertex2f(x + radius * (float)cos(angle), y + radius * (float)sin(angle));
    }
    glEnd();
}
static void person(float x, float y, Color value)
{
    circle(x,y,5,value);
    rectangle(x-4,y+7,8,13,value);
    rectangle(x-5,y+21,3,6,value);
    rectangle(x+2,y+21,3,6,value);
}
static void text(float x, float y, float max_width, Color value, bool heading, const char *format, ...)
{
    char buffer[320];
    va_list args;
    va_start(args, format);
    (void)vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    void *font = heading ? GLUT_BITMAP_HELVETICA_18 : GLUT_BITMAP_HELVETICA_12;
    color(value);
    glRasterPos2f(x,y);
    float used = 0;
    for (const unsigned char *p = (const unsigned char *)buffer; *p; ++p) {
        int char_width = glutBitmapWidth(font, *p);
        if (used + char_width > max_width) break;
        glutBitmapCharacter(font, *p);
        used += char_width;
    }
}
static float wrapped(float x, float y, float max_width, Color value, const char *message)
{
    char row[160];
    size_t count = 0;
    float used = 0;
    for (const unsigned char *p = (const unsigned char *)message; ; ++p) {
        int char_width = *p ? glutBitmapWidth(GLUT_BITMAP_HELVETICA_12, *p) : 0;
        if (*p == 0 || used + char_width > max_width || count + 1 >= sizeof(row)) {
            row[count] = '\0';
            text(x,y,max_width,value,false,"%s",row);
            y += 15;
            count = 0; used = 0;
            if (!*p) break;
        }
        row[count++] = (char)*p;
        used += char_width;
    }
    return y;
}
static void hit(float x, float y, float w, float h, uint64_t ticket, int action)
{
    if (hit_count < (int)(sizeof(hits)/sizeof(hits[0])))
        hits[hit_count++] = (Hit){x,y,w,h,ticket,action};
}
static Color state_color(FamilyState state)
{
    if (state == COMPLETED) return green;
    if (state == LEFT_UNHAPPY || state == REJECTED) return red;
    if (state == STOPPED) return amber;
    return blue;
}
static void panel(float x, float y, float w, float h, const char *title)
{
    rectangle(x,y,w,h,white);
    rectangle(x,y,w,3,line_color);
    text(x+14,y+29,w-28,ink,true,"%s",title);
}
static const Family *find_family(uint64_t ticket)
{
    if (!ticket) return NULL;
    for (int i = 0; i < FAMILY_SLOTS; ++i)
        if (frame.families[i].state != EMPTY && frame.families[i].ticket == ticket) return &frame.families[i];
    for (int i = 0; i < frame.history_count; ++i)
        if (frame.history[i].ticket == ticket) return &frame.history[i];
    return NULL;
}
static void pager(float x, float y, float w, int page, int pages, int previous, int next)
{
    rectangle(x,y-15,48,23,pale_blue);
    rectangle(x+w-48,y-15,48,23,pale_blue);
    text(x+8,y,w,blue,false,"Prev");
    text(x+w-40,y,45,blue,false,"Next");
    text(x+62,y,w-124,muted,false,"%d / %d",page+1,pages);
    hit(x,y-15,48,23,0,previous); hit(x+w-48,y-15,48,23,0,next);
}

static void draw_waiting(float x, float y, float w, float h, double elapsed)
{
    panel(x,y,w,h,"Waiting area");
    int indices[FAMILY_SLOTS], count = 0;
    for (int i = 0; i < FAMILY_SLOTS; ++i) {
        if (frame.families[i].state != WAITING) continue;
        int j = count;
        while (j && frame.families[indices[j-1]].ticket > frame.families[i].ticket) {
            indices[j] = indices[j-1]; --j;
        }
        indices[j] = i; ++count;
    }
    int rows = (int)((h - 100) / 53);
    if (rows < 1) rows = 1;
    waiting_pages = count ? (count+rows-1)/rows : 1;
    if (waiting_page >= waiting_pages) waiting_page = waiting_pages-1;
    int shown = 0;
    for (int i = waiting_page*rows; i < count && shown < rows; ++i,++shown) {
        const Family *family = &frame.families[indices[i]];
        float top = y+61+shown*53;
        rectangle(x+10,top,w-20,47,family->ticket == selected_ticket ? pale_blue : background);
        person(x+27,top+10,blue);
        text(x+45,top+18,w-60,ink,false,"Ticket #%" PRIu64 "   %d %s",family->ticket,family->baby_count,family->baby_count==1?"baby":"babies");
        text(x+45,top+36,w-60,muted,false,"WAITING  %.1fs / %ds",elapsed-family->arrived,gui_cfg->max_wait);
        hit(x+10,top,w-20,47,family->ticket,0);
    }
    if (!count) text(x+14,y+88,w-28,muted,false,"No families waiting.");
    text(x+14,y+h-42,w-28,muted,false,"%d on other pages",count-shown);
    pager(x+14,y+h-19,w-28,waiting_page,waiting_pages,1,2);
}

static void draw_history(float x, float y, float w, float h)
{
    panel(x,y,w,h,"Recent departures");
    int rows = (int)((h-94)/40);
    if (rows < 1) rows=1;
    history_pages = frame.history_count ? (frame.history_count+rows-1)/rows : 1;
    if (history_page >= history_pages) history_page=history_pages-1;
    for (int row=0; row<rows; ++row) {
        int offset=history_page*rows+row;
        if (offset>=frame.history_count) break;
        int index=(frame.history_next-1-offset+HISTORY_SIZE)%HISTORY_SIZE;
        const Family *family=&frame.history[index];
        float top=y+58+row*40;
        if (family->ticket==selected_ticket) rectangle(x+10,top,w-20,36,pale_blue);
        rectangle(x+12,top+3,3,28,state_color(family->state));
        text(x+24,top+14,w-38,state_color(family->state),false,"#%" PRIu64 "  %s",family->ticket,family_state_name(family->state));
        if (family->counter<0) text(x+24,top+30,w-38,muted,false,"Saved %d/%d | counter: unassigned",family->saved_count,family->baby_count);
        else text(x+24,top+30,w-38,muted,false,"Saved %d/%d | counter %d",family->saved_count,family->baby_count,family->counter+1);
        hit(x+10,top,w-20,36,family->ticket,0);
    }
    pager(x+14,y+h-18,w-28,history_page,history_pages,3,4);
}

static void draw_counters(float x, float y, float w, float h)
{
    panel(x,y,w,h,"Registration counters");
    int columns=gui_cfg->num_counters==1?1:2;
    int rows=(gui_cfg->num_counters+columns-1)/columns;
    float card_w=(w-30-(columns-1)*10)/columns;
    float card_h=(h-58-(rows-1)*9)/rows;
    if (card_h>152) card_h=152;
    for (int i=0; i<gui_cfg->num_counters; ++i) {
        const Counter *counter=&frame.counters[i];
        float cx=x+15+(i%columns)*(card_w+10), cy=y+45+(i/columns)*(card_h+9);
        Color status=counter->state==PROCESSING?blue:counter->state==AVAILABLE?green:counter->state==RESTING?amber:muted;
        rectangle(cx,cy,card_w,card_h,background);
        rectangle(cx,cy,4,card_h,status);
        text(cx+12,cy+20,card_w-24,status,false,"Counter %d  %s",i+1,counter_state_name(counter->state));
        if (counter->ticket) text(cx+12,cy+39,card_w-24,ink,false,"Ticket #%" PRIu64 "   %d/%d saved",counter->ticket,counter->saved_count,counter->baby_count);
        else text(cx+12,cy+39,card_w-24,muted,false,"%s",counter->state==AVAILABLE?"Ready for a family":"No active family");
        text(cx+12,cy+57,card_w-24,ink,false,"Total registered: %" PRIu64,counter->registered);
        float progress=counter->baby_count?(float)counter->saved_count/counter->baby_count:0;
        rectangle(cx+12,cy+card_h-12,card_w-24,4,line_color);
        rectangle(cx+12,cy+card_h-12,(card_w-24)*progress,4,status);
        if (card_h>108) person(cx+card_w-24,cy+64,status);
        if (counter->ticket) hit(cx,cy,card_w,card_h,counter->ticket,0);
    }
}

static void draw_details(float x, float y, float w, float h)
{
    panel(x,y,w,h,"Selected family");
    const Family *family=find_family(selected_ticket);
    if (!family) {
        if (selected_ticket) {
            text(x+14,y+62,w-28,muted,false,"Ticket #%" PRIu64 " is outside recent history.",selected_ticket);
            wrapped(x+14,y+85,w-28,muted,"Choose another ticket in the waiting area, at a counter, or in recent departures.");
        }
        baby_pages=1; return;
    }
    text(x+14,y+60,w-28,state_color(family->state),true,"Ticket #%" PRIu64 "  %s",family->ticket,family_state_name(family->state));
    if (family->counter<0) text(x+14,y+81,w-28,ink,false,"%d babies | %d saved | counter: unassigned",family->baby_count,family->saved_count);
    else text(x+14,y+81,w-28,ink,false,"%d babies | %d saved | assigned counter: %d",family->baby_count,family->saved_count,family->counter+1);
    char buffer[160];
    (void)snprintf(buffer,sizeof(buffer),"Surname: %s",family->last_name);
    float next=wrapped(x+14,y+103,w-28,ink,buffer);
    text(x+14,next+3,w-28,ink,false,"Father ID: %09" PRIu32 "   Mother ID: %09" PRIu32,family->father_id,family->mother_id);
    (void)snprintf(buffer,sizeof(buffer),"Hospital: %s",family->hospital);
    next=wrapped(x+14,next+25,w-28,ink,buffer);
    double waited=family->state==WAITING ? elapsed_locked(&frame)-family->arrived
        : family->counter>=0 ? family->service_started-family->arrived : family->departed-family->arrived;
    text(x+14,next+4,w-28,muted,false,"Wait: %.2fs | arrived: %.2fs",waited,family->arrived);
    next+=22;
    int rows=(int)((y+h-next-55)/111);
    if (rows<1) rows=1;
    if (rows>4) rows=4;
    baby_pages=(family->baby_count+rows-1)/rows;
    if (baby_page>=baby_pages) baby_page=baby_pages-1;
    for (int row=0; row<rows; ++row) {
        int i=baby_page*rows+row;
        if (i>=family->baby_count) break;
        const Baby *baby=&family->babies[i];
        float top=next+row*111;
        rectangle(x+10,top,w-20,104,background);
        (void)snprintf(buffer,sizeof(buffer),"Baby %d: %s",i+1,baby->first_name);
        float baseline=wrapped(x+20,top+18,w-40,ink,buffer);
        text(x+20,baseline+2,w-40,ink,false,"Gender: %c  |  Born %04d-%02d-%02d",baby->gender,baby->date.year,baby->date.month,baby->date.day);
        text(x+20,baseline+20,w-40,ink,false,"Time: %02d:%02d:%02d",baby->time.hour,baby->time.minute,baby->time.second);
        if (baby->saved) text(x+20,baseline+39,w-40,green,false,"SAVED   Registration #%" PRIu64,baby->registration);
        else text(x+20,baseline+39,w-40,amber,false,"NOT YET SAVED   Registration: unassigned");
    }
    if (baby_pages>1) pager(x+14,y+h-18,w-28,baby_page,baby_pages,5,6);
}

static void draw_events(float x, float y, float w, float h)
{
    panel(x,y,w,h,"Recent events");
    int rows=(int)((h-49)/18);
    for (int row=0; row<rows && row<frame.event_count; ++row) {
        int index=(frame.event_next-1-row+EVENT_SIZE)%EVENT_SIZE;
        text(x+14,y+49+row*18,w-28,muted,false,"%.2fs  %s",frame.events[index].elapsed,frame.events[index].text);
    }
}

static void display(void)
{
    glClearColor(background.r,background.g,background.b,1);
    glClear(GL_COLOR_BUFFER_BIT);
    hit_count=0;
    double elapsed=elapsed_locked(&frame);
    text(20,32,width-40,ink,true,"CIVIL STATUS DEPARTMENT  /  Newborn registration");
    text(20,59,width-40,frame.running?green:red,false,"%s  |  Elapsed %.1fs  |  %s",
        frame.running?"RUNNING":"STOPPED",elapsed,
        frame.running?"Simulation active":stop_reason_name(frame.reason));
    if (!frame.running) text(20,79,width-40,muted,false,"%s",frame.stop_detail);
    float metric_w=(width-70)/4.0f;
    const char *labels[]={"WAITING FAMILIES","REGISTERED BABIES","UNHAPPY FAMILIES","COMPLETED FAMILIES"};
    uint64_t values[]={(uint64_t)frame.waiting,frame.registered,frame.unhappy,frame.completed};
    for (int i=0;i<4;++i) {
        float x=20+i*(metric_w+10);
        rectangle(x,94,metric_w,39,white);
        text(x+12,118,metric_w-24,i==2?red:ink,false,"%s: %" PRIu64,labels[i],values[i]);
    }
    float left_w=width*0.245f, right_w=width*0.315f;
    float middle_x=40+left_w, middle_w=width-left_w-right_w-80;
    float right_x=width-right_w-20;
    float waiting_h=height*0.54f-145;
    draw_waiting(20,145,left_w,waiting_h,elapsed);
    draw_history(20,145+waiting_h+15,left_w,height-200-waiting_h);
    draw_counters(middle_x,145,middle_w,height-330);
    draw_events(middle_x,height-170,middle_w,130);
    draw_details(right_x,145,right_w,height-185);
    glutSwapBuffers();
}

static void select_ticket(uint64_t ticket)
{
    selected_ticket=ticket; baby_page=0;
    const Family *family=find_family(ticket);
    if (gui_ipc->debug && family) printf("GUI SELECT ticket=%" PRIu64 " state=%s babies=%d first=%s saved=%d\n",
        ticket,family_state_name(family->state),family->baby_count,family->babies[0].first_name,family->saved_count);
}
static void action(int number)
{
    if (number==1) waiting_page=(waiting_page+waiting_pages-1)%waiting_pages;
    if (number==2) waiting_page=(waiting_page+1)%waiting_pages;
    if (number==3) history_page=(history_page+history_pages-1)%history_pages;
    if (number==4) history_page=(history_page+1)%history_pages;
    if (number==5) baby_page=(baby_page+baby_pages-1)%baby_pages;
    if (number==6) baby_page=(baby_page+1)%baby_pages;
    glutPostRedisplay();
}
static void close_request(void)
{
    if (closing) return;
    closing=true;
    if (ipc_lock(gui_ipc)==0) {
        gui_ipc->shared->gui_closed=true;
        stop_locked(gui_ipc,GUI_CLOSED,"OpenGL window closed by user");
        ipc_unlock(gui_ipc);
    }
    glutLeaveMainLoop();
}
static void keyboard(unsigned char key, int x, int y)
{
    (void)x; (void)y;
    if (key=='q'||key=='Q'||key==27) close_request();
    else if (key=='[') action(3);
    else if (key==']') action(4);
}
static void special(int key, int x, int y)
{
    (void)x; (void)y;
    if (key==GLUT_KEY_LEFT) action(1);
    if (key==GLUT_KEY_RIGHT) action(2);
    if (key==GLUT_KEY_UP) action(5);
    if (key==GLUT_KEY_DOWN) action(6);
}
static void mouse(int button, int state, int x, int y)
{
    if (button!=GLUT_LEFT_BUTTON || state!=GLUT_DOWN) return;
    for (int i=0;i<hit_count;++i) {
        const Hit *area=&hits[i];
        if (x>=area->x && x<=area->x+area->w && y>=area->y && y<=area->y+area->h) {
            if (area->ticket) select_ticket(area->ticket); else action(area->action);
            glutPostRedisplay(); break;
        }
    }
}
static void reshape(int w, int h)
{
    /* Fixed-pixel bitmap fonts stay readable; enforce a documented usable minimum. */
    if (w<1240 || h<900) { glutReshapeWindow(w<1240?1240:w,h<900?900:h); return; }
    width=w; height=h;
    glViewport(0,0,w,h);
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0,w,h,0,-1,1);
    glMatrixMode(GL_MODELVIEW); glLoadIdentity();
}
static void refresh(int unused)
{
    (void)unused;
    if (caught_signal) (void)request_stop(gui_ipc,USER_SIGNAL,"GUI received termination signal",true);
    if (ipc_snapshot(gui_ipc,&frame)==-1) { glutLeaveMainLoop(); return; }
    if (frame.close_gui) { glutLeaveMainLoop(); return; }
    if (!selected_ticket) {
        for (int i=0;i<FAMILY_SLOTS;++i) if (frame.families[i].state!=EMPTY &&
            (!selected_ticket||frame.families[i].ticket<selected_ticket)) selected_ticket=frame.families[i].ticket;
    }
    glutPostRedisplay();
    glutTimerFunc((unsigned int)gui_cfg->gui_refresh_ms,refresh,0);
}

int gui_run(Ipc *ipc, const Config *cfg)
{
    gui_ipc=ipc; gui_cfg=cfg;
    int argc=1;
    char name[]="gui";
    char *argv[]={name,NULL};
    /* Graphics initialization happens here, in the gui program started by fork+exec. */
    glutInit(&argc,argv);
    glutInitDisplayMode(GLUT_DOUBLE|GLUT_RGB);
    glutInitWindowSize(width,height);
    glutSetOption(GLUT_ACTION_ON_WINDOW_CLOSE,GLUT_ACTION_CONTINUE_EXECUTION);
    window_id=glutCreateWindow("Civil Status Department - ENCS4330");
    if (window_id<=0) return 1;
    if (install_signal_handlers()==-1) { perror("GUI sigaction"); return 1; }
    glutDisplayFunc(display); glutReshapeFunc(reshape); glutKeyboardFunc(keyboard);
    glutSpecialFunc(special); glutMouseFunc(mouse); glutCloseFunc(close_request);
    if (ipc_lock(ipc)==-1) return 1;
    ipc->shared->gui_ready=true;
    event_locked(ipc,"GUI",0,"OpenGL office ready");
    ipc_unlock(ipc);
    if (ipc->debug) printf("GUI RENDERER %s\n",(const char *)glGetString(GL_RENDERER));
    if (ipc_snapshot(ipc,&frame)==-1) return 1;
    glutTimerFunc(0,refresh,0);
    glutMainLoop();
    return 0;
}
