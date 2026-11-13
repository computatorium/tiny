#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include "config.h"
#define TAU 6.283185307179586
#define HI(a,b) ((a)>(b)?(a):(b))
#define LO(a,b) ((a)<(b)?(a):(b))
#define RED(c) (((c)>>16)&255)
#define GREEN(c) (((c)>>8)&255)
#define BLUE(c) ((c)&255)
#if FPS<1 || TICK_COUNT<1 || HOUR_EVERY<1 || WIDTH<1 || HEIGHT<1 || MIN_WIDTH<1 || MIN_HEIGHT<1 || FONT_SIZE<1 || PADDING<0
#error Invalid config
#endif

static inline double floori(double x){int64_t n=(int64_t)x;return n-(n>x);}
static inline double ceili(double x){return -floori(-x);}
#ifndef CLOCK_TERMINAL
static inline long roundi(double x){return (long)(x+(x<0?-.5:.5));}
#endif
static double wave(double x){x-=TAU*(long)(x/TAU);if(x>TAU/2)x-=TAU;if(x<-TAU/2)x+=TAU;if(x>TAU/4)x=TAU/2-x;if(x<-TAU/4)x=-TAU/2-x;double t=x*x;return x*(1+t*(-1./6+t*(1./120+t*(-1./5040+t*(1./362880+t*(-1./39916800+t*(1./6227020800+t*(-1./1307674368000+t*(1./355687428096000-t/121645100408832000.)))))))));}
static double cwav(double x){return wave(x+TAU/4);}
static double W=WIDTH,H=HEIGHT,cx,cy,r;static int chrome;
#ifndef CLOCK_TERMINAL
static int run=1;
#endif
enum{AN,TI,DA,SE,SM,DE,RO,DK,TO,RE,NOPT};
static struct{const char*s;int v,g;}o[]={
 {"Analog face",SHOW_ANALOG,0},{"Digital time",SHOW_TIME,0},{"Date",SHOW_DATE,0},{"Second hand",SHOW_SECONDS,0},{"Smooth seconds",SMOOTH_SECONDS,0},
 {"Decorations",DECORATED,1},{"Round strokes",ROUND_CAPS,1},{"Dark titlebar",DARK_TITLEBAR,1},{"Always on top",ALWAYS_ON_TOP,2},{"Resizable",RESIZABLE,2}};
#define V(i) o[i].v
static void ink(unsigned),stroke(double,double,double,double,double),dot(double,double,double),text(const char*,double,double),paint(void);
static double measure(const char*);
static int waitms(void){struct timespec t;timespec_get(&t,TIME_UTC);return V(SM)&&V(AN)&&V(SE)?HI(1,(int)ceili(1000./FPS)):(int)HI(1,(1000000000-t.tv_nsec+999999)/1000000);}
#ifndef CLOCK_TERMINAL
static const char*groups[]={"Clock","Appearance","Window"};
static void block(double,double,double,double),render(void),apply(int),quit(void),menu_close(void);static int ui_button(int,int,int),ui_hover(int,int),ui_key(unsigned),ui_is_open(void),resize_handle(int,int);
#endif

#if defined(CLOCK_TERMINAL)
#include <signal.h>
#include <stdint.h>
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#include <conio.h>
#include <io.h>
#else
#include <unistd.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#endif
static uint16_t*cells;static unsigned pen;static int cols,rows,scan,failed;static const unsigned palette[]={BACKGROUND,FOREGROUND,TICK_COLOR,HOUR_TICK_COLOR,HOUR_COLOR,MINUTE_COLOR,SECOND_COLOR};static volatile sig_atomic_t alive=1;
#ifndef _WIN32
static volatile sig_atomic_t paused;
#endif
static char output[512];static size_t used;static void flush(void);
static void append(const char*s,size_t n){if(n>sizeof output-used)flush();if(failed)return;memcpy(output+used,s,n);used+=n;}
static void escape(const char*f,unsigned a,unsigned b,unsigned c){char s[64];int n=snprintf(s,sizeof s,f,a,b,c);if(n>0&&(size_t)n<sizeof s)append(s,(size_t)n);}
static void flush(void){size_t at=0;while(at<used){
#ifdef _WIN32
 DWORD n;if(!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),output+at,(DWORD)LO(used-at,0x7fffffffu),&n,0)||!n){failed=1;alive=0;break;}
#else
 ssize_t n=write(1,output+at,used-at);if(n<0&&errno==EINTR)continue;if(n<=0){failed=1;alive=0;break;}
#endif
 at+=(size_t)n;}used=0;}
static void screen(int on){const char*s=on?"\033[?1049h\033[?25l\033[0m":"\033[0m\033[?25h\033[?1049l";append(s,strlen(s));if(on){escape("\033[48;2;%u;%u;%um",RED(BACKGROUND),GREEN(BACKGROUND),BLUE(BACKGROUND));append("\033[2J",4);}flush();}
static void ink(unsigned c){for(pen=0;pen<6&&palette[pen]!=c;pen++);}
static void point(int x,int y,char c){if(x>=0&&x<cols&&y==scan)cells[x]=(uint16_t)((pen<<8)|(unsigned char)c);}
static void stroke(double x,double y,double u,double v,double width){(void)width;int a=(int)floori(x/8),b=(int)floori(y/16),c=(int)floori(u/8),d=(int)floori(v/16);if(scan<LO(b,d)||scan>HI(b,d))return;int dx=abs(c-a),dy=-abs(d-b),sx=a<c?1:-1,sy=b<d?1:-1,e=dx+dy;for(;;){point(a,b,'*');if(a==c&&b==d)break;int z=2*e;if(z>=dy)e+=dy,a+=sx;if(z<=dx)e+=dx,b+=sy;}}
static void dot(double x,double y,double radius){(void)radius;point((int)floori(x/8),(int)floori(y/16),'o');}
static double measure(const char*s){int n=0;for(;*s;s++)n+=((unsigned char)*s&0xc0)!=0x80;return n*8.;}
static void text(const char*s,double x,double y){for(;*s;s++)if(((unsigned char)*s&0xc0)!=0x80){point((int)floori(x/8),(int)floori(y/16),(unsigned char)*s<128?*s:'?');x+=8;}}
static void stop(int s){
#ifndef _WIN32
 if(s==SIGTSTP){paused=1;return;}
#else
 (void)s;
#endif
 alive=0;}
int main(void){unsigned last=~0u;int status=0;
#ifdef _WIN32
 HANDLE out=GetStdHandle(STD_OUTPUT_HANDLE);DWORD mode;if(!_isatty(_fileno(stdin))||!GetConsoleMode(out,&mode)||!SetConsoleMode(out,mode|4))return fputs("clock: VT terminal required\n",stderr),1;
#else
 struct termios old,raw;if(!isatty(0)||!isatty(1)||tcgetattr(0,&old))return fputs("clock: terminal required\n",stderr),1;raw=old;raw.c_lflag&=(tcflag_t)~(ICANON|ECHO);raw.c_cc[VMIN]=raw.c_cc[VTIME]=0;if(tcsetattr(0,TCSANOW,&raw))return 1;struct sigaction sa={0};sa.sa_handler=stop;sigemptyset(&sa.sa_mask);sigaction(SIGQUIT,&sa,0);sigaction(SIGTSTP,&sa,0);
#endif
 signal(SIGINT,stop);signal(SIGTERM,stop);screen(1);
 while(alive){
#ifdef _WIN32
  CONSOLE_SCREEN_BUFFER_INFO b;if(!GetConsoleScreenBufferInfo(out,&b)){status=1;break;}int c=HI(1,b.srWindow.Right-b.srWindow.Left),r=HI(1,b.srWindow.Bottom-b.srWindow.Top);
#else
  if(paused){tcsetattr(0,TCSANOW,&old);screen(0);signal(SIGTSTP,SIG_DFL);raise(SIGTSTP);sigaction(SIGTSTP,&sa,0);paused=0;if(!alive)break;if(tcsetattr(0,TCSANOW,&raw)){status=1;break;}screen(1);last=~0u;}
  struct winsize b={0};ioctl(1,TIOCGWINSZ,&b);int c=b.ws_col?HI(1,b.ws_col-1):79,r=b.ws_row?HI(1,b.ws_row-1):23;
#endif
  if(c!=cols){uint16_t*p=realloc(cells,(size_t)c*sizeof*cells);if(!p){status=1;break;}cells=p;}if(c!=cols||r!=rows){append("\033[2J",4);last=~0u;}cols=c;rows=r;W=cols*8.;H=rows*16.;
  for(scan=0;scan<rows;scan++){memset(cells,0,(size_t)cols*sizeof*cells);paint();escape("\033[%u;1H",(unsigned)scan+1,0,0);for(int x=0;x<cols;x++){unsigned v=cells[x],color=palette[v>>8];char ch=(char)(v&255);if(ch&&color!=last)escape("\033[38;2;%u;%u;%um",RED(color),GREEN(color),BLUE(color)),last=color;if(!ch)ch=' ';append(&ch,1);}}
  flush();int delay=waitms();
#ifdef _WIN32
  for(int i=0;i<delay&&alive;i+=10){if(_kbhit()){int k=_getch();if(!k||k==224)_getch();else if(k==QUIT_KEY||k==27)alive=0;}Sleep((DWORD)LO(10,delay-i));}
#else
  struct pollfd fd={0,POLLIN,0};if(poll(&fd,1,delay)>0){if(fd.revents&(POLLHUP|POLLERR|POLLNVAL))alive=0;else{char s[64];ssize_t z=read(0,s,sizeof s);for(ssize_t i=0;i<z;i++)if((unsigned char)s[i]==QUIT_KEY)alive=0;else if(s[i]==27){if(i+1==z&&poll(&fd,1,25)==0)alive=0;else if(i+1<z&&(s[i+1]=='['||s[i+1]=='O')){i+=2;while(i<z&&(unsigned char)s[i]<0x40)i++;}}}}
#endif
 }
 screen(0);
#ifdef _WIN32
 SetConsoleMode(out,mode);
#else
 tcsetattr(0,TCSANOW,&old);
#endif
 free(cells);return status||failed;
}
#elif defined(CLOCK_WAYLAND)

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#define NO_TOP 1

static const struct wl_interface xdg_surface_interface,xdg_toplevel_interface,zxdg_toplevel_decoration_v1_interface;
static const struct wl_interface *wm_surface_types[]={&xdg_surface_interface,&wl_surface_interface},*surface_top_types[]={&xdg_toplevel_interface};
static const struct wl_interface *move_types[]={&wl_seat_interface,NULL},*resize_types[]={&wl_seat_interface,NULL,NULL};
static const struct wl_interface *decoration_types[]={&zxdg_toplevel_decoration_v1_interface,&xdg_toplevel_interface};
static const struct wl_message wm_requests[]={{"destroy","",NULL},{"create_positioner","n",NULL},{"get_xdg_surface","no",wm_surface_types},{"pong","u",NULL}};
static const struct wl_message wm_events[]={{"ping","u",NULL}};
static const struct wl_interface xdg_wm_base_interface={"xdg_wm_base",1,4,wm_requests,1,wm_events};
static const struct wl_message surface_requests[]={{"destroy","",NULL},{"get_toplevel","n",surface_top_types},{"get_popup","n?oo",NULL},{"set_window_geometry","iiii",NULL},{"ack_configure","u",NULL}};
static const struct wl_message surface_events[]={{"configure","u",NULL}};
static const struct wl_interface xdg_surface_interface={"xdg_surface",1,5,surface_requests,1,surface_events};
static const struct wl_message top_requests[]={{"destroy","",NULL},{"set_parent","?o",NULL},{"set_title","s",NULL},{"set_app_id","s",NULL},{"show_window_menu","ouii",NULL},{"move","ou",move_types},{"resize","ouu",resize_types},{"set_max_size","ii",NULL},{"set_min_size","ii",NULL},{"set_maximized","",NULL},{"unset_maximized","",NULL},{"set_fullscreen","?o",NULL},{"unset_fullscreen","",NULL},{"set_minimized","",NULL}};
static const struct wl_message top_events[]={{"configure","iia",NULL},{"close","",NULL}};
static const struct wl_interface xdg_toplevel_interface={"xdg_toplevel",1,14,top_requests,2,top_events};
static const struct wl_message manager_requests[]={{"destroy","",NULL},{"get_toplevel_decoration","no",decoration_types}};
static const struct wl_interface zxdg_decoration_manager_v1_interface={"zxdg_decoration_manager_v1",1,2,manager_requests,0,NULL};
static const struct wl_message decoration_requests[]={{"destroy","",NULL},{"set_mode","u",NULL},{"unset_mode","",NULL}};
static const struct wl_message decoration_events[]={{"configure","u",NULL}};
static const struct wl_interface zxdg_toplevel_decoration_v1_interface={"zxdg_toplevel_decoration_v1",1,3,decoration_requests,1,decoration_events};
#define WP(p) ((struct wl_proxy*)(p))
#define WR(p,n,...) wl_proxy_marshal(WP(p),n,__VA_ARGS__)
static struct wl_display *wd;
static struct wl_compositor *wc;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct wl_keyboard *keyboard;
static struct wl_surface *surface,*cursor;
static struct wl_buffer *cursorbuffer;
static struct wl_proxy *wm,*shell,*top,*decomgr,*deco;
static struct wl_callback *frame;
static struct xkb_context *xcontext;
static struct xkb_keymap *xmap;
static struct xkb_state *xstate;
static int sw=WIDTH,sh=HEIGHT,pw,ph,serverdecor,pendingdecor,configured,dirty=1,rgb565,px,py,shift,alt,ioerror;
static uint32_t wlpen;

static struct WBuf{struct wl_buffer*b;void*p;size_t size;int w,h,stride,busy;} buffers[2],*target;
static void apply(int),quit(void);
static void render(void);
static int ui_button(int,int,int),ui_hover(int,int);
static int ui_key(unsigned);
static void menu_close(void);
static void quit(void){run=0;}
static void ink(unsigned c){wlpen=rgb565?(((c>>19)&31)<<11)|(((c>>10)&63)<<5)|((c>>3)&31):c;}
static void pixel(int x,int y){if(target&&x>=0&&y>=0&&x<target->w&&y<target->h){char*p=(char*)target->p+(size_t)y*target->stride;if(rgb565)((uint16_t*)p)[x]=(uint16_t)wlpen;else((uint32_t*)p)[x]=wlpen;}}
static void block(double x,double y,double w,double h){int a=(int)floori(x),b=(int)floori(y),c=(int)ceili(x+w),d=(int)ceili(y+h);a=HI(0,a);c=LO(target->w,c);b=HI(0,b);d=LO(target->h,d);for(int j=b;j<d;j++)for(int i=a;i<c;i++)pixel(i,j);}
static void dot(double x,double y,double r){int a=(int)floori(x-r),b=(int)ceili(x+r),c=(int)floori(y-r),d=(int)ceili(y+r);a=HI(0,a);b=LO(target->w-1,b);c=HI(0,c);d=LO(target->h-1,d);for(int j=c;j<=d;j++)for(int i=a;i<=b;i++)if((i-x)*(i-x)+(j-y)*(j-y)<=r*r)pixel(i,j);}
static void stroke(double x,double y,double u,double v,double w){if(w<=0)return;double dx=u-x,dy=v-y,n=dx*dx+dy*dy,r=HI(.5,w/2);int a=HI(0,(int)floori(LO(x,u)-r)),b=LO(target->w-1,(int)ceili(HI(x,u)+r)),c=HI(0,(int)floori(LO(y,v)-r)),d=LO(target->h-1,(int)ceili(HI(y,v)+r));for(int j=c;j<=d;j++)for(int i=a;i<=b;i++){double t=n?((i-x)*dx+(j-y)*dy)/n:0;if(V(RO))t=HI(0,LO(1,t));else if(t<0||t>1)continue;double xx=i-x-t*dx,yy=j-y-t*dy;if(xx*xx+yy*yy<=r*r)pixel(i,j);}}
static void buffer_free(struct WBuf*b){if(b->b)wl_buffer_destroy(b->b);if(b->p)munmap(b->p,b->size);memset(b,0,sizeof*b);}
static void released(void*data,struct wl_buffer*b){(void)b;struct WBuf*buf=data;buf->busy=0;if(buf->w!=sw||buf->h!=sh)buffer_free(buf);}
static const struct wl_buffer_listener buffer_listener={released};
static int buffer_new(struct WBuf*b){int bytes=rgb565?2:4;if(sw<=0||sh<=0||sw>INT32_MAX/bytes-1)return 0;size_t stride=((size_t)sw*bytes+3)&~(size_t)3,size=stride*(size_t)sh;if(size>INT32_MAX||size/stride!=(size_t)sh)return 0;char name[]="/tmp/clock-shm-XXXXXX";int fd=mkstemp(name);if(fd<0)return 0;unlink(name);fcntl(fd,F_SETFD,FD_CLOEXEC);if(ftruncate(fd,(off_t)size)<0){close(fd);return 0;}void*p=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);if(p==MAP_FAILED){close(fd);return 0;}struct wl_shm_pool*pool=wl_shm_create_pool(shm,fd,(int)size);close(fd);if(!pool){munmap(p,size);return 0;}struct wl_buffer*wb=wl_shm_pool_create_buffer(pool,0,sw,sh,(int)stride,rgb565?WL_SHM_FORMAT_RGB565:WL_SHM_FORMAT_XRGB8888);wl_shm_pool_destroy(pool);if(!wb){munmap(p,size);return 0;}*b=(struct WBuf){wb,p,size,sw,sh,(int)stride,0};wl_buffer_add_listener(wb,&buffer_listener,b);return 1;}
static void frame_done(void*data,struct wl_callback*c,uint32_t time){(void)data;(void)time;wl_callback_destroy(c);frame=NULL;}
static const struct wl_callback_listener frame_listener={frame_done};
static void redraw(void){if(!dirty||!configured||frame)return;target=NULL;for(int i=0;i<2;i++)if(!buffers[i].busy&&buffers[i].b&&(buffers[i].w!=sw||buffers[i].h!=sh))buffer_free(&buffers[i]);for(int i=0;i<2;i++)if(!buffers[i].busy){target=&buffers[i];if(target->w!=sw||target->h!=sh)buffer_free(target);if(!target->b&&!buffer_new(target)){fputs("clock: cannot allocate Wayland buffer\n",stderr);ioerror=1;quit();return;}break;}if(!target)return;W=sw;H=sh;render();target->busy=1;wl_surface_attach(surface,target->b,0,0);wl_surface_damage(surface,0,0,sw,sh);frame=wl_surface_frame(surface);wl_callback_add_listener(frame,&frame_listener,NULL);wl_surface_commit(surface);dirty=0;}
static void size_hints(void){if(!top)return;int h=MIN_HEIGHT;WR(top,8,V(RE)?MIN_WIDTH:sw,V(RE)?h:sh);WR(top,7,V(RE)?0:sw,V(RE)?0:sh);}
static void apply(int which){(void)which;V(TO)=0;chrome=V(DE)&&!serverdecor?12:0;if(deco)WR(deco,1,V(DE)?2u:1u);size_hints();dirty=1;}
static void ping(void*data,struct wl_proxy*p,uint32_t serial){(void)data;WR(p,3,serial);}
static void shell_configure(void*data,struct wl_proxy*p,uint32_t serial){(void)data;WR(p,4,serial);serverdecor=pendingdecor==2;chrome=V(DE)&&!serverdecor?12:0;if(pw>0)sw=pw;if(ph>0)sh=ph;sw=HI(1,sw);sh=HI(1,sh);configured=1;dirty=1;}
static void top_configure(void*data,struct wl_proxy*p,int32_t w,int32_t h,struct wl_array*states){(void)data;(void)p;(void)states;pw=w;ph=h;}
static void top_close(void*data,struct wl_proxy*p){(void)data;(void)p;quit();}
static void deco_configure(void*data,struct wl_proxy*p,uint32_t mode){(void)data;(void)p;pendingdecor=(int)mode;}
static void (*wm_listener[])(void)={(void(*)(void))ping};
static void (*shell_listener[])(void)={(void(*)(void))shell_configure};
static void (*top_listener[])(void)={(void(*)(void))top_configure,(void(*)(void))top_close};
static void (*deco_listener[])(void)={(void(*)(void))deco_configure};

static void cursor_init(void){if(cursor||!shm)return;char name[]="/tmp/clock-cursor-XXXXXX";int fd=mkstemp(name);if(fd<0)return;unlink(name);size_t size=16*20*4;if(ftruncate(fd,(off_t)size)<0){close(fd);return;}uint32_t*p=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);if(p==MAP_FAILED){close(fd);return;}memset(p,0,size);for(int y=0;y<16;y++)for(int x=0;x<12;x++){int inside=(y<12&&x<=y/1.5)||(y>=10&&y<16&&x>=3&&x<=5);if(inside)p[y*16+x]=(x==0||x>=(int)(y/1.5)||y==15)?0xff101010u:0xffeeeeeeu;}struct wl_shm_pool*pool=wl_shm_create_pool(shm,fd,(int)size);close(fd);if(pool){cursorbuffer=wl_shm_pool_create_buffer(pool,0,16,20,16*4,WL_SHM_FORMAT_ARGB8888);wl_shm_pool_destroy(pool);}munmap(p,size);if(cursorbuffer){cursor=wl_compositor_create_surface(wc);wl_surface_attach(cursor,cursorbuffer,0,0);wl_surface_damage(cursor,0,0,16,20);wl_surface_commit(cursor);}}
static void pointer_enter(void*d,struct wl_pointer*p,uint32_t serial,struct wl_surface*s,wl_fixed_t x,wl_fixed_t y){(void)d;(void)s;px=wl_fixed_to_int(x);py=wl_fixed_to_int(y);cursor_init();if(cursor)wl_pointer_set_cursor(p,serial,cursor,0,0);}
static void pointer_leave(void*d,struct wl_pointer*p,uint32_t serial,struct wl_surface*s){(void)d;(void)p;(void)serial;(void)s;}
static void pointer_motion(void*d,struct wl_pointer*p,uint32_t t,wl_fixed_t x,wl_fixed_t y){(void)d;(void)p;(void)t;px=wl_fixed_to_int(x);py=wl_fixed_to_int(y);if(ui_hover(px,py))dirty=1;}
static void pointer_button(void*d,struct wl_pointer*p,uint32_t serial,uint32_t t,uint32_t button,uint32_t state){(void)d;(void)p;(void)t;if(state!=WL_POINTER_BUTTON_STATE_PRESSED)return;int b=button==0x110?1:button==0x111?3:0;if(!b)return;if(b==1&&alt&&V(RE)){static const uint32_t e[8]={5,1,9,8,10,2,6,4};menu_close();WR(top,6,seat,serial,e[resize_handle(px,py)]);dirty=1;return;}if(b==1&&shift){menu_close();WR(top,5,seat,serial);return;}if(ui_button(b,px,py)){dirty=1;return;}if(b==1&&chrome&&py<chrome){WR(top,5,seat,serial);return;}if(b==1&&V(RE)){int l=px<5,r=px>=sw-5,t=py<5,bottom=py>=sh-5;uint32_t edge=t?(l?5:r?9:1):bottom?(l?6:r?10:2):l?4:r?8:0;if(edge){menu_close();WR(top,6,seat,serial,edge);}}}
static void pointer_axis(void*d,struct wl_pointer*p,uint32_t time,uint32_t axis,wl_fixed_t value){(void)d;(void)p;(void)time;(void)axis;(void)value;}
static void pointer_frame(void*d,struct wl_pointer*p){(void)d;(void)p;}
static void pointer_axis_source(void*d,struct wl_pointer*p,uint32_t source){(void)d;(void)p;(void)source;}
static void pointer_axis_stop(void*d,struct wl_pointer*p,uint32_t time,uint32_t axis){(void)d;(void)p;(void)time;(void)axis;}
static void pointer_axis_discrete(void*d,struct wl_pointer*p,uint32_t axis,int32_t discrete){(void)d;(void)p;(void)axis;(void)discrete;}
static const struct wl_pointer_listener pointer_listener={.enter=pointer_enter,.leave=pointer_leave,.motion=pointer_motion,.button=pointer_button,.axis=pointer_axis,.frame=pointer_frame,.axis_source=pointer_axis_source,.axis_stop=pointer_axis_stop,.axis_discrete=pointer_axis_discrete};
static void keyboard_keymap(void*d,struct wl_keyboard*k,uint32_t format,int32_t fd,uint32_t size){(void)d;(void)k;if(format!=WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1||!size){close(fd);return;}char*p=mmap(NULL,size,PROT_READ,MAP_PRIVATE,fd,0);close(fd);if(p==MAP_FAILED)return;struct xkb_keymap*m=NULL;if(p[size-1]==0)m=xkb_keymap_new_from_string(xcontext,p,XKB_KEYMAP_FORMAT_TEXT_V1,0);munmap(p,size);if(!m)return;struct xkb_state*s=xkb_state_new(m);if(!s){xkb_keymap_unref(m);return;}if(xstate)xkb_state_unref(xstate);if(xmap)xkb_keymap_unref(xmap);xstate=s;xmap=m;}
static void keyboard_enter(void*d,struct wl_keyboard*k,uint32_t serial,struct wl_surface*s,struct wl_array*keys){(void)d;(void)k;(void)serial;(void)s;(void)keys;}
static void keyboard_leave(void*d,struct wl_keyboard*k,uint32_t serial,struct wl_surface*s){(void)d;(void)k;(void)serial;(void)s;shift=alt=0;}
static void keyboard_key(void*d,struct wl_keyboard*k,uint32_t serial,uint32_t time,uint32_t key,uint32_t state){(void)d;(void)k;(void)serial;(void)time;if(state==WL_KEYBOARD_KEY_STATE_PRESSED&&xstate){xkb_keysym_t sym=xkb_state_key_get_one_sym(xstate,key+8);ui_key(sym);dirty=1;}}
static void keyboard_modifiers(void*d,struct wl_keyboard*k,uint32_t serial,uint32_t depressed,uint32_t latched,uint32_t locked,uint32_t group){(void)d;(void)k;(void)serial;if(xstate){xkb_state_update_mask(xstate,depressed,latched,locked,0,0,group);shift=xkb_state_mod_name_is_active(xstate,XKB_MOD_NAME_SHIFT,XKB_STATE_MODS_EFFECTIVE)>0;alt=xkb_state_mod_name_is_active(xstate,XKB_MOD_NAME_ALT,XKB_STATE_MODS_EFFECTIVE)>0;}}
static void keyboard_repeat(void*d,struct wl_keyboard*k,int32_t rate,int32_t delay){(void)d;(void)k;(void)rate;(void)delay;}
static const struct wl_keyboard_listener keyboard_listener={keyboard_keymap,keyboard_enter,keyboard_leave,keyboard_key,keyboard_modifiers,keyboard_repeat};
static void seat_caps(void*d,struct wl_seat*s,uint32_t caps){(void)d;if((caps&WL_SEAT_CAPABILITY_POINTER)&&!pointer){pointer=wl_seat_get_pointer(s);wl_pointer_add_listener(pointer,&pointer_listener,NULL);}else if(!(caps&WL_SEAT_CAPABILITY_POINTER)&&pointer){wl_pointer_destroy(pointer);pointer=NULL;}if((caps&WL_SEAT_CAPABILITY_KEYBOARD)&&!keyboard){keyboard=wl_seat_get_keyboard(s);wl_keyboard_add_listener(keyboard,&keyboard_listener,NULL);}else if(!(caps&WL_SEAT_CAPABILITY_KEYBOARD)&&keyboard){wl_keyboard_destroy(keyboard);keyboard=NULL;shift=alt=0;}}
static void seat_name(void*d,struct wl_seat*s,const char*n){(void)d;(void)s;(void)n;}
static const struct wl_seat_listener seat_listener={seat_caps,seat_name};
static void shm_format(void*d,struct wl_shm*s,uint32_t f){(void)d;(void)s;if(f==WL_SHM_FORMAT_RGB565)rgb565=1;}
static const struct wl_shm_listener shm_listener={shm_format};
static void global(void*d,struct wl_registry*r,uint32_t name,const char*type,uint32_t version){(void)d;if(!strcmp(type,"wl_compositor"))wc=wl_registry_bind(r,name,&wl_compositor_interface,LO(version,4));else if(!strcmp(type,"wl_shm")){shm=wl_registry_bind(r,name,&wl_shm_interface,1);wl_shm_add_listener(shm,&shm_listener,NULL);}else if(!strcmp(type,"xdg_wm_base")){wm=wl_registry_bind(r,name,&xdg_wm_base_interface,1);wl_proxy_add_listener(wm,wm_listener,NULL);}else if(!strcmp(type,"wl_seat")&&!seat){seat=wl_registry_bind(r,name,&wl_seat_interface,LO(version,5));wl_seat_add_listener(seat,&seat_listener,NULL);}else if(!strcmp(type,"zxdg_decoration_manager_v1"))decomgr=wl_registry_bind(r,name,&zxdg_decoration_manager_v1_interface,1);}
static void global_remove(void*d,struct wl_registry*r,uint32_t name){(void)d;(void)r;(void)name;}
static const struct wl_registry_listener registry_listener={global,global_remove};
static int64_t millis(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
int main(void){int result=1;wd=wl_display_connect(NULL);if(!wd){fputs("clock: no Wayland display\n",stderr);return 1;}xcontext=xkb_context_new(0);if(!xcontext)goto done;struct wl_registry*registry=wl_display_get_registry(wd);wl_registry_add_listener(registry,&registry_listener,NULL);if(wl_display_roundtrip(wd)<0||!wc||!shm||!wm)goto registry_done;if(wl_display_roundtrip(wd)<0)goto registry_done;surface=wl_compositor_create_surface(wc);shell=wl_proxy_marshal_constructor(wm,2,&xdg_surface_interface,NULL,surface);wl_proxy_add_listener(shell,shell_listener,NULL);top=wl_proxy_marshal_constructor(shell,1,&xdg_toplevel_interface,NULL);wl_proxy_add_listener(top,top_listener,NULL);WR(top,2,TITLE);WR(top,3,"clock");if(decomgr){deco=wl_proxy_marshal_constructor(decomgr,1,&zxdg_toplevel_decoration_v1_interface,NULL,top);wl_proxy_add_listener(deco,deco_listener,NULL);}apply(-1);wl_surface_commit(surface);int64_t deadline=millis();while(run){if(wl_display_dispatch_pending(wd)<0){ioerror=1;break;}int64_t now=millis();if(now>=deadline){dirty=1;deadline=now+waitms();}redraw();if(!run)break;while(wl_display_prepare_read(wd)!=0)if(wl_display_dispatch_pending(wd)<0){ioerror=1;quit();break;}if(!run)break;int flush=wl_display_flush(wd);if(flush<0&&errno!=EAGAIN){wl_display_cancel_read(wd);ioerror=1;break;}struct pollfd fd={wl_display_get_fd(wd),POLLIN|(flush<0?POLLOUT:0),0};int delay=(int)HI(0,LO(INT32_MAX,deadline-millis()));int n=poll(&fd,1,delay);if(n<0&&errno==EINTR){wl_display_cancel_read(wd);continue;}if(n<0||(fd.revents&(POLLERR|POLLHUP|POLLNVAL))){wl_display_cancel_read(wd);ioerror=1;break;}if(fd.revents&POLLIN){if(wl_display_read_events(wd)<0){ioerror=1;break;}}else wl_display_cancel_read(wd);if(wl_display_dispatch_pending(wd)<0){ioerror=1;break;}}result=ioerror;
registry_done:wl_registry_destroy(registry);
done:if(frame)wl_callback_destroy(frame);for(int i=0;i<2;i++)buffer_free(&buffers[i]);if(deco){wl_proxy_marshal(deco,0);wl_proxy_destroy(deco);}if(top){wl_proxy_marshal(top,0);wl_proxy_destroy(top);}if(shell){wl_proxy_marshal(shell,0);wl_proxy_destroy(shell);}if(surface)wl_surface_destroy(surface);if(cursor)wl_surface_destroy(cursor);if(cursorbuffer)wl_buffer_destroy(cursorbuffer);if(pointer)wl_pointer_destroy(pointer);if(keyboard)wl_keyboard_destroy(keyboard);if(seat)wl_seat_destroy(seat);if(decomgr){wl_proxy_marshal(decomgr,0);wl_proxy_destroy(decomgr);}if(wm){wl_proxy_marshal(wm,0);wl_proxy_destroy(wm);}if(shm)wl_shm_destroy(shm);if(wc)wl_compositor_destroy(wc);if(xstate)xkb_state_unref(xstate);if(xmap)xkb_keymap_unref(xmap);if(xcontext)xkb_context_unref(xcontext);wl_display_disconnect(wd);return result;}
#undef WP
#undef WR
#elif defined(CLOCK_X11)
#include <xcb/xcb.h>
#include <poll.h>
#include <errno.h>
static xcb_connection_t*xc;static xcb_screen_t*xs;static xcb_window_t window;static xcb_gcontext_t gc;static uint32_t rm,gm,bm,last=~0u;static int dirty=1,failed;static const unsigned palette[]={BACKGROUND,FOREGROUND,TICK_COLOR,HOUR_TICK_COLOR,HOUR_COLOR,MINUTE_COLOR,SECOND_COLOR};static uint32_t pixels[7];
enum{PROTO,CLOSE,MOTIF,STATE,ABOVE,MOVE,HINTS,UTF8,NAME,THEME,NA};static xcb_atom_t atoms[NA];
static void quit(void){run=0;}
static uint32_t channel(unsigned c,uint32_t mask){if(!mask)return 0;unsigned shift=0;while(!(mask&1))mask>>=1,shift++;return ((c*mask+127)/255)<<shift;}
static void ink(unsigned c){uint32_t p=channel(RED(c),rm)|channel(GREEN(c),gm)|channel(BLUE(c),bm);if(!rm){int i=0;while(i<6&&palette[i]!=c)i++;p=pixels[i];}if(p!=last)xcb_change_gc(xc,gc,XCB_GC_FOREGROUND,&p),last=p;}
static void block(double x,double y,double w,double h){xcb_rectangle_t r={(int16_t)roundi(x),(int16_t)roundi(y),(uint16_t)HI(0,roundi(w)),(uint16_t)HI(0,roundi(h))};if(r.width&&r.height)xcb_poly_fill_rectangle(xc,window,gc,1,&r);}
static void stroke(double x,double y,double u,double v,double width){uint32_t a[]={(uint32_t)HI(1,roundi(width)),V(RO)?XCB_CAP_STYLE_ROUND:XCB_CAP_STYLE_BUTT};xcb_change_gc(xc,gc,XCB_GC_LINE_WIDTH|XCB_GC_CAP_STYLE,a);xcb_point_t p[]={{(int16_t)roundi(x),(int16_t)roundi(y)},{(int16_t)roundi(u),(int16_t)roundi(v)}};xcb_poly_line(xc,XCB_COORD_MODE_ORIGIN,window,gc,2,p);}
static void dot(double x,double y,double r){xcb_arc_t a={(int16_t)roundi(x-r),(int16_t)roundi(y-r),(uint16_t)roundi(2*r),(uint16_t)roundi(2*r),0,360*64};xcb_poly_fill_arc(xc,window,gc,1,&a);}
static void message(xcb_atom_t type,uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e){xcb_client_message_event_t v={0};v.response_type=XCB_CLIENT_MESSAGE;v.format=32;v.window=window;v.type=type;v.data.data32[0]=a;v.data.data32[1]=b;v.data.data32[2]=c;v.data.data32[3]=d;v.data.data32[4]=e;xcb_send_event(xc,0,xs->root,XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT|XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,(char*)&v);}
static void apply(int i){uint32_t hints[18]={0},motif[]={2,0,V(DE)?1:0,0,0};hints[0]=(1u<<4)|(1u<<5);hints[5]=V(RE)?MIN_WIDTH:(uint32_t)W;hints[6]=V(RE)?MIN_HEIGHT:(uint32_t)H;hints[7]=V(RE)?65535:(uint32_t)W;hints[8]=V(RE)?65535:(uint32_t)H;xcb_change_property(xc,XCB_PROP_MODE_REPLACE,window,XCB_ATOM_WM_NORMAL_HINTS,atoms[HINTS],32,18,hints);xcb_change_property(xc,XCB_PROP_MODE_REPLACE,window,atoms[MOTIF],atoms[MOTIF],32,5,motif);const char*s=V(DK)?"dark":"light";xcb_change_property(xc,XCB_PROP_MODE_REPLACE,window,atoms[THEME],atoms[UTF8],8,(uint32_t)strlen(s),s);if(i==TO)message(atoms[STATE],V(TO)?1:0,atoms[ABOVE],0,1,0);dirty=1;}
int main(void){int n;xc=xcb_connect(NULL,&n);if(xcb_connection_has_error(xc)){fputs("clock: no X11 display\n",stderr);xcb_disconnect(xc);return 1;}xcb_screen_iterator_t si=xcb_setup_roots_iterator(xcb_get_setup(xc));while(n--)xcb_screen_next(&si);xs=si.data;for(xcb_depth_iterator_t d=xcb_screen_allowed_depths_iterator(xs);d.rem;xcb_depth_next(&d))for(xcb_visualtype_iterator_t v=xcb_depth_visuals_iterator(d.data);v.rem;xcb_visualtype_next(&v))if(v.data->visual_id==xs->root_visual)rm=v.data->red_mask,gm=v.data->green_mask,bm=v.data->blue_mask;
 if(!rm){for(int i=0;i<7;i++){unsigned c=palette[i];xcb_alloc_color_reply_t*p=xcb_alloc_color_reply(xc,xcb_alloc_color(xc,xs->default_colormap,RED(c)*257,GREEN(c)*257,BLUE(c)*257),NULL);pixels[i]=p?p->pixel:(RED(c)+GREEN(c)+BLUE(c)>382?xs->white_pixel:xs->black_pixel);free(p);}}
 const char*names[]={"WM_PROTOCOLS","WM_DELETE_WINDOW","_MOTIF_WM_HINTS","_NET_WM_STATE","_NET_WM_STATE_ABOVE","_NET_WM_MOVERESIZE","WM_SIZE_HINTS","UTF8_STRING","_NET_WM_NAME","_GTK_THEME_VARIANT"};for(int i=0;i<NA;i++){xcb_intern_atom_reply_t*r=xcb_intern_atom_reply(xc,xcb_intern_atom(xc,0,(uint16_t)strlen(names[i]),names[i]),NULL);if(!r){xcb_disconnect(xc);return 1;}atoms[i]=r->atom;free(r);}
 window=xcb_generate_id(xc);uint32_t values[]={0,XCB_EVENT_MASK_EXPOSURE|XCB_EVENT_MASK_STRUCTURE_NOTIFY|XCB_EVENT_MASK_KEY_PRESS|XCB_EVENT_MASK_BUTTON_PRESS|XCB_EVENT_MASK_POINTER_MOTION};xcb_create_window(xc,XCB_COPY_FROM_PARENT,window,xs->root,0,0,WIDTH,HEIGHT,0,XCB_WINDOW_CLASS_INPUT_OUTPUT,xs->root_visual,XCB_CW_BACK_PIXEL|XCB_CW_EVENT_MASK,values);gc=xcb_generate_id(xc);uint32_t graphics=0;xcb_create_gc(xc,gc,window,XCB_GC_GRAPHICS_EXPOSURES,&graphics);xcb_change_property(xc,XCB_PROP_MODE_REPLACE,window,atoms[PROTO],XCB_ATOM_ATOM,32,1,&atoms[CLOSE]);xcb_change_property(xc,XCB_PROP_MODE_REPLACE,window,atoms[NAME],atoms[UTF8],8,sizeof TITLE-1,TITLE);xcb_change_property(xc,XCB_PROP_MODE_REPLACE,window,XCB_ATOM_WM_NAME,XCB_ATOM_STRING,8,sizeof TITLE-1,TITLE);static const char cl[]="clock\0Clock";xcb_change_property(xc,XCB_PROP_MODE_REPLACE,window,XCB_ATOM_WM_CLASS,XCB_ATOM_STRING,8,sizeof cl,cl);if(V(TO))xcb_change_property(xc,XCB_PROP_MODE_REPLACE,window,atoms[STATE],XCB_ATOM_ATOM,32,1,&atoms[ABOVE]);apply(-1);xcb_map_window(xc,window);
 while(run&&!xcb_connection_has_error(xc)){xcb_generic_event_t*e;while((e=xcb_poll_for_event(xc))){switch(e->response_type&127){case XCB_EXPOSE:dirty=1;break;case XCB_CONFIGURE_NOTIFY:{xcb_configure_notify_event_t*v=(void*)e;W=v->width;H=v->height;dirty=1;break;}case XCB_CLIENT_MESSAGE:if(((xcb_client_message_event_t*)e)->type==atoms[PROTO]&&((xcb_client_message_event_t*)e)->data.data32[0]==atoms[CLOSE])quit();break;
 case XCB_MOTION_NOTIFY:{xcb_motion_notify_event_t*v=(void*)e;dirty|=ui_hover(v->event_x,v->event_y);break;}
 case XCB_BUTTON_PRESS:{xcb_button_press_event_t*v=(void*)e;if(v->detail==1&&V(RE)&&(v->state&XCB_MOD_MASK_1)){menu_close();xcb_ungrab_pointer(xc,XCB_CURRENT_TIME);message(atoms[MOVE],v->root_x,v->root_y,(uint32_t)resize_handle(v->event_x,v->event_y),1,1);dirty=1;break;}if(v->detail==1&&(v->state&XCB_MOD_MASK_SHIFT)){menu_close();xcb_ungrab_pointer(xc,XCB_CURRENT_TIME);message(atoms[MOVE],v->root_x,v->root_y,8,1,1);dirty=1;break;}if(ui_button(v->detail,v->event_x,v->event_y)){dirty=1;break;}if(v->detail==1&&!V(DE)&&V(RE)){int l=v->event_x<5,r=v->event_x>=W-5,t=v->event_y<5,b=v->event_y>=H-5,d=t?(l?0:r?2:1):b?(l?6:r?4:5):l?7:r?3:-1;if(d>=0){xcb_ungrab_pointer(xc,XCB_CURRENT_TIME);message(atoms[MOVE],v->root_x,v->root_y,(uint32_t)d,1,1);}}break;}
 case XCB_KEY_PRESS:{xcb_key_press_event_t*v=(void*)e;xcb_get_keyboard_mapping_reply_t*m=xcb_get_keyboard_mapping_reply(xc,xcb_get_keyboard_mapping(xc,v->detail,1),NULL);if(m){xcb_keysym_t*keys=xcb_get_keyboard_mapping_keysyms(m);int k=(v->state&XCB_MOD_MASK_SHIFT)&&m->keysyms_per_keycode>1?1:0;if(m->keysyms_per_keycode)dirty|=ui_key(keys[k]?keys[k]:keys[0]);free(m);}break;}
 case 0:{xcb_generic_error_t*v=(void*)e;fprintf(stderr,"clock: X11 error %u request %u\n",v->error_code,v->major_code);failed=1;run=0;break;}}free(e);}
 if(!run){break;}if(dirty){render();dirty=0;}xcb_flush(xc);struct pollfd fd={xcb_get_file_descriptor(xc),POLLIN,0};int v=poll(&fd,1,waitms());if(!v)dirty=1;else if(v<0&&errno!=EINTR)break;else if(fd.revents&(POLLHUP|POLLERR|POLLNVAL))break;}
 int status=failed||xcb_connection_has_error(xc)!=0;xcb_free_gc(xc,gc);xcb_destroy_window(xc,window);xcb_disconnect(xc);return status;}
#elif defined(__APPLE__)
#import <Cocoa/Cocoa.h>
static NSWindow*window;static NSTimer*timer;static CGContextRef cg;
static void quit(void){run=0;[NSApp stop:nil];[NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];}
static void ink(unsigned c){CGContextSetRGBStrokeColor(cg,RED(c)/255.,GREEN(c)/255.,BLUE(c)/255.,1);CGContextSetRGBFillColor(cg,RED(c)/255.,GREEN(c)/255.,BLUE(c)/255.,1);}
static void block(double x,double y,double w,double h){CGContextFillRect(cg,CGRectMake(x,y,w,h));}
static void stroke(double x,double y,double u,double v,double w){CGContextSetLineWidth(cg,w);CGContextSetLineCap(cg,V(RO)?kCGLineCapRound:kCGLineCapButt);CGContextMoveToPoint(cg,x,y);CGContextAddLineToPoint(cg,u,v);CGContextStrokePath(cg);}
static void dot(double x,double y,double r){CGContextFillEllipseInRect(cg,CGRectMake(x-r,y-r,2*r,2*r));}
@interface Clock:NSView<NSWindowDelegate>{NSPoint start;NSRect frame;int edges;}
-(void)tick:(NSTimer*)t;
@end
@interface Window:NSWindow
@end
@implementation Window
-(BOOL)canBecomeKeyWindow{return YES;}
-(BOOL)canBecomeMainWindow{return YES;}
@end
static void apply(int i){(void)i;BOOL key=window.keyWindow;NSRect content=[window contentRectForFrameRect:window.frame];NSUInteger style=V(DE)?NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable:NSWindowStyleMaskBorderless;if(V(RE))style|=NSWindowStyleMaskResizable;
 if(window.styleMask!=style){window.styleMask=style;[window setFrame:[window frameRectForContentRect:content] display:YES];}window.level=V(TO)?NSFloatingWindowLevel:NSNormalWindowLevel;window.contentMinSize=NSMakeSize(MIN_WIDTH,MIN_HEIGHT);window.appearance=V(DE)&&V(DK)?[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua]:nil;if(key)[window makeKeyWindow];[window makeFirstResponder:window.contentView];[(Clock*)window.contentView tick:nil];}
@implementation Clock
-(BOOL)isFlipped{return YES;}
-(BOOL)isOpaque{return YES;}
-(BOOL)acceptsFirstResponder{return YES;}
-(void)drawRect:(NSRect)b{(void)b;W=self.bounds.size.width;H=self.bounds.size.height;cg=NSGraphicsContext.currentContext.CGContext;render();}
-(void)tick:(NSTimer*)t{(void)t;[timer invalidate];self.needsDisplay=YES;timer=[NSTimer timerWithTimeInterval:waitms()/1000. target:self selector:@selector(tick:) userInfo:nil repeats:NO];[NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];}
-(void)keyDown:(NSEvent*)e{unsigned k=0;switch(e.keyCode){case 123:k=0xff51;break;case 124:k=0xff53;break;case 125:k=0xff54;break;case 126:k=0xff52;break;default:{NSString*s=e.charactersIgnoringModifiers;if(s.length)k=[s characterAtIndex:0];}}if(ui_key(k))self.needsDisplay=YES;else [super keyDown:e];}
-(void)rightMouseDown:(NSEvent*)e{NSPoint p=[self convertPoint:e.locationInWindow fromView:nil];if(ui_button(3,(int)p.x,(int)p.y))self.needsDisplay=YES;}
-(void)mouseDown:(NSEvent*)e{edges=0;NSPoint p=[self convertPoint:e.locationInWindow fromView:nil];if(V(RE)&&(e.modifierFlags&NSEventModifierFlagOption)){static const int e[8]={5,4,6,2,10,8,9,1};menu_close();edges=e[resize_handle((int)p.x,(int)p.y)];start=NSEvent.mouseLocation;frame=self.window.frame;self.needsDisplay=YES;return;}if(e.modifierFlags&NSEventModifierFlagShift){menu_close();[self.window performWindowDragWithEvent:e];self.needsDisplay=YES;return;}if(ui_button(1,(int)p.x,(int)p.y)){self.needsDisplay=YES;return;}if(!V(DE)&&V(RE)){edges=(p.x<5?1:p.x>=W-5?2:0)|(p.y<5?4:p.y>=H-5?8:0);if(edges){start=NSEvent.mouseLocation;frame=self.window.frame;}}}
-(void)mouseDragged:(NSEvent*)e{(void)e;if(!edges)return;NSPoint p=NSEvent.mouseLocation;double dx=p.x-start.x,dy=p.y-start.y;NSRect f=frame;if(edges&1){f.size.width=HI(MIN_WIDTH,frame.size.width-dx);f.origin.x=NSMaxX(frame)-f.size.width;}if(edges&2)f.size.width=HI(MIN_WIDTH,frame.size.width+dx);if(edges&4)f.size.height=HI(MIN_HEIGHT,frame.size.height+dy);if(edges&8){f.size.height=HI(MIN_HEIGHT,frame.size.height-dy);f.origin.y=NSMaxY(frame)-f.size.height;}[self.window setFrame:f display:YES];}
-(void)mouseUp:(NSEvent*)e{(void)e;edges=0;}
-(void)mouseMoved:(NSEvent*)e{NSPoint p=[self convertPoint:e.locationInWindow fromView:nil];if(ui_hover((int)p.x,(int)p.y))self.needsDisplay=YES;}
-(void)windowWillClose:(NSNotification*)n{(void)n;quit();}
@end
int main(void){@autoreleasepool{[NSApplication sharedApplication];[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];window=[[Window alloc] initWithContentRect:NSMakeRect(0,0,WIDTH,HEIGHT) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];window.title=@TITLE;window.opaque=YES;window.hasShadow=NO;window.releasedWhenClosed=NO;Clock*v=[Clock new];window.contentView=v;window.delegate=v;window.acceptsMouseMovedEvents=YES;[v addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved|NSTrackingActiveInKeyWindow|NSTrackingInVisibleRect owner:v userInfo:nil]];apply(-1);[window center];[window makeKeyAndOrderFront:nil];[window makeFirstResponder:v];if(@available(macOS 14,*))[NSApp activate];else [NSApp activateIgnoringOtherApps:YES];[NSApp run];[timer invalidate];window.delegate=nil;[window orderOut:nil];}return 0;}
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static HWND window;static HDC dc;static UINT dpi=96;static double scale=1;static COLORREF color;static int np;
static struct{COLORREF c;DWORD w;int cap;HPEN p;}pens[8];
static UINT(WINAPI*wdpi)(HWND);static BOOL(WINAPI*adjust)(LPRECT,DWORD,BOOL,DWORD,UINT);
static void quit(void){run=0;if(window)DestroyWindow(window);}
static void wide(const char*s,wchar_t*t,int n){if(!MultiByteToWideChar(CP_UTF8,0,s,-1,t,n))t[0]=0;}
static void reset(void){for(int i=0;i<8;i++)if(pens[i].p)DeleteObject(pens[i].p),pens[i].p=0;np=0;}
static DWORD style(void){return (V(DE)?WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX:WS_POPUP)|(V(RE)?WS_THICKFRAME|WS_MAXIMIZEBOX:0);}
static void frame(RECT*r,DWORD s){if(V(DE)&&(!adjust||!adjust(r,s,FALSE,0,dpi)))AdjustWindowRectEx(r,s,FALSE,0);}
static void ink(unsigned c){color=RGB(RED(c),GREEN(c),BLUE(c));SetDCBrushColor(dc,color);SetDCPenColor(dc,color);}
static void block(double x,double y,double w,double h){RECT r={(LONG)roundi(x*scale),(LONG)roundi(y*scale),(LONG)roundi((x+w)*scale),(LONG)roundi((y+h)*scale)};FillRect(dc,&r,GetStockObject(DC_BRUSH));}
static void stroke(double x,double y,double u,double v,double width){DWORD w=(DWORD)HI(1,roundi(width*scale));HGDIOBJ p;if(w==1)p=GetStockObject(DC_PEN);else{int i;for(i=0;i<8;i++)if(pens[i].p&&pens[i].c==color&&pens[i].w==w&&pens[i].cap==V(RO))break;if(i==8){i=np++%8;if(pens[i].p)DeleteObject(pens[i].p);LOGBRUSH b={BS_SOLID,color,0};pens[i].c=color;pens[i].w=w;pens[i].cap=V(RO);pens[i].p=ExtCreatePen(PS_GEOMETRIC|PS_SOLID|(V(RO)?PS_ENDCAP_ROUND:PS_ENDCAP_FLAT),w,&b,0,0);}p=pens[i].p;}if(p){HGDIOBJ old=SelectObject(dc,p);MoveToEx(dc,roundi(x*scale),roundi(y*scale),0);LineTo(dc,roundi(u*scale),roundi(v*scale));SelectObject(dc,old);}}
static void dot(double x,double y,double r){HGDIOBJ b=SelectObject(dc,GetStockObject(DC_BRUSH)),p=SelectObject(dc,GetStockObject(NULL_PEN));Ellipse(dc,roundi((x-r)*scale),roundi((y-r)*scale),roundi((x+r)*scale),roundi((y+r)*scale));SelectObject(dc,b);SelectObject(dc,p);}
static void apply(int i){if(!window)return;if(i==DE||i==RE){RECT r;POINT p={0};GetClientRect(window,&r);ClientToScreen(window,&p);DWORD s=style()|((DWORD)GetWindowLongPtrW(window,GWL_STYLE)&(WS_VISIBLE|WS_DISABLED|WS_MAXIMIZE|WS_MINIMIZE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS));frame(&r,s);SetWindowLongPtrW(window,GWL_STYLE,s);if(IsZoomed(window))SetWindowPos(window,0,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);else SetWindowPos(window,0,p.x+r.left,p.y+r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);}if(i==TO)SetWindowPos(window,V(TO)?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);if(V(DE)&&(i==DK||i==DE||i<0)){HMODULE m=LoadLibraryW(L"dwmapi.dll");if(m){typedef HRESULT(WINAPI*Dwm)(HWND,DWORD,LPCVOID,DWORD);Dwm f=(Dwm)(void*)GetProcAddress(m,"DwmSetWindowAttribute");BOOL dark=V(DK);if(f&&FAILED(f(window,20,&dark,sizeof dark)))f(window,19,&dark,sizeof dark);FreeLibrary(m);}}if(i==RO)reset();SetTimer(window,1,(UINT)waitms(),0);InvalidateRect(window,0,FALSE);}
static LRESULT CALLBACK event(HWND w,UINT m,WPARAM a,LPARAM b){switch(m){
 case WM_NCCALCSIZE:if(!V(DE))return 0;break;
 case WM_NCHITTEST:if(!V(DE)){if(V(RE)&&!IsZoomed(w)&&!ui_is_open()&&!((GetKeyState(VK_SHIFT)|GetKeyState(VK_MENU))&0x8000)){RECT r;GetWindowRect(w,&r);int x=(short)LOWORD(b),y=(short)HIWORD(b),e=(int)HI(1,5*scale),l=x<r.left+e,t=y<r.top+e,rt=x>=r.right-e,bt=y>=r.bottom-e;return t?(l?HTTOPLEFT:rt?HTTOPRIGHT:HTTOP):bt?(l?HTBOTTOMLEFT:rt?HTBOTTOMRIGHT:HTBOTTOM):l?HTLEFT:rt?HTRIGHT:HTCLIENT;}return HTCLIENT;}break;
 case WM_LBUTTONDOWN:case WM_RBUTTONDOWN:{int x=(int)floori((short)LOWORD(b)/scale),y=(int)floori((short)HIWORD(b)/scale);if(m==WM_LBUTTONDOWN&&V(RE)&&(GetKeyState(VK_MENU)&0x8000)){static const int e[8]={HTTOPLEFT,HTTOP,HTTOPRIGHT,HTRIGHT,HTBOTTOMRIGHT,HTBOTTOM,HTBOTTOMLEFT,HTLEFT};menu_close();POINT p;GetCursorPos(&p);ReleaseCapture();SendMessageW(w,WM_NCLBUTTONDOWN,e[resize_handle(x,y)],MAKELPARAM(p.x,p.y));InvalidateRect(w,0,FALSE);return 0;}if(m==WM_LBUTTONDOWN&&(a&MK_SHIFT)){menu_close();ReleaseCapture();SendMessageW(w,WM_NCLBUTTONDOWN,HTCAPTION,0);InvalidateRect(w,0,FALSE);return 0;}if(ui_button(m==WM_RBUTTONDOWN?3:1,x,y))InvalidateRect(w,0,FALSE);return 0;}
 case WM_CONTEXTMENU:if(b==-1){if(ui_button(3,(int)W/2,(int)H/2))InvalidateRect(w,0,FALSE);}return 0;
 case WM_MOUSEMOVE:if(ui_hover((int)floori((short)LOWORD(b)/scale),(int)floori((short)HIWORD(b)/scale)))InvalidateRect(w,0,FALSE);return 0;
 case WM_KEYDOWN:{unsigned k=a==VK_LEFT?0xff51:a==VK_UP?0xff52:a==VK_RIGHT?0xff53:a==VK_DOWN?0xff54:a==VK_APPS?0xff67:0;if(k&&ui_key(k)){InvalidateRect(w,0,FALSE);return 0;}break;}
 case WM_CHAR:if(ui_key((unsigned)a))InvalidateRect(w,0,FALSE);return 0;
 case WM_ERASEBKGND:return 1;
 case WM_SIZE:InvalidateRect(w,0,FALSE);return 0;
 case WM_TIMER:SetTimer(w,1,(UINT)waitms(),0);InvalidateRect(w,0,FALSE);return 0;
 case WM_GETMINMAXINFO:{RECT r={0,0,(LONG)roundi(MIN_WIDTH*scale),(LONG)roundi(MIN_HEIGHT*scale)};frame(&r,style());MINMAXINFO*p=(MINMAXINFO*)b;p->ptMinTrackSize=(POINT){r.right-r.left,r.bottom-r.top};if(!V(DE)){MONITORINFO mi={0};mi.cbSize=sizeof mi;if(GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&mi)){p->ptMaxPosition=(POINT){mi.rcWork.left-mi.rcMonitor.left,mi.rcWork.top-mi.rcMonitor.top};p->ptMaxSize=(POINT){mi.rcWork.right-mi.rcWork.left,mi.rcWork.bottom-mi.rcWork.top};}}return 0;}
 case WM_DPICHANGED:dpi=LOWORD(a);scale=dpi/96.;reset();{RECT*r=(RECT*)b;SetWindowPos(w,0,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);}return 0;
 case WM_PAINT:{PAINTSTRUCT p;dc=BeginPaint(w,&p);RECT r;GetClientRect(w,&r);if(dc&&r.right>0&&r.bottom>0){W=r.right/scale;H=r.bottom/scale;render();}EndPaint(w,&p);dc=0;return 0;}
 case WM_DESTROY:KillTimer(w,1);reset();run=0;window=0;PostQuitMessage(0);return 0;
 }return DefWindowProcW(w,m,a,b);}
int WINAPI WinMain(HINSTANCE instance,HINSTANCE prev,LPSTR args,int show){(void)prev;(void)args;HMODULE user=GetModuleHandleW(L"user32.dll");typedef BOOL(WINAPI*Aware)(HANDLE);Aware aware=(Aware)(void*)GetProcAddress(user,"SetProcessDpiAwarenessContext");if(!aware||!aware((HANDLE)-4))SetProcessDPIAware();wdpi=(void*)GetProcAddress(user,"GetDpiForWindow");adjust=(void*)GetProcAddress(user,"AdjustWindowRectExForDpi");HDC screen=GetDC(0);dpi=GetDeviceCaps(screen,LOGPIXELSX);ReleaseDC(0,screen);scale=dpi/96.;WNDCLASSW wc={0};wc.lpfnWndProc=event;wc.hInstance=instance;wc.hCursor=LoadCursorW(0,MAKEINTRESOURCEW(32512));wc.lpszClassName=L"TinyClock";if(!RegisterClassW(&wc))return 1;DWORD s=style();RECT r={0,0,(LONG)roundi(WIDTH*scale),(LONG)roundi(HEIGHT*scale)};frame(&r,s);wchar_t title[128];wide(TITLE,title,128);window=CreateWindowExW(V(TO)?WS_EX_TOPMOST:0,wc.lpszClassName,title,s,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,0,0,instance,0);if(!window)return 1;if(wdpi){dpi=wdpi(window);scale=dpi/96.;r=(RECT){0,0,(LONG)roundi(WIDTH*scale),(LONG)roundi(HEIGHT*scale)};frame(&r,s);SetWindowPos(window,0,0,0,r.right-r.left,r.bottom-r.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);}apply(-1);ShowWindow(window,show);MSG msg;int status;while((status=GetMessageW(&msg,0,0,0))>0)TranslateMessage(&msg),DispatchMessageW(&msg);if(status<0&&window)DestroyWindow(window);return status<0;}
#else
#error Select a supported backend
#endif
#ifndef CLOCK_TERMINAL

static const unsigned char font[64][5]={
{0,0,0,0,0},{0,0,95,0,0},{0,7,0,7,0},{20,127,20,127,20},
{36,42,127,42,18},{35,19,108,98,1},{54,73,85,34,80},{0,4,3,0,0},
{0,28,34,65,0},{0,65,34,28,0},{42,28,62,28,42},{8,8,62,8,8},
{0,64,48,0,0},{8,8,8,8,8},{0,0,96,96,0},{64,48,8,6,1},
{62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{65,73,73,73,54},
{24,20,18,127,16},{79,73,73,73,49},{62,73,73,73,48},{1,113,9,5,3},
{54,73,73,73,54},{6,73,73,73,62},{0,0,54,54,0},{0,64,54,22,0},
{8,20,34,65,0},{20,20,20,20,20},{0,65,34,20,8},{2,1,81,9,6},
{62,65,93,85,30},{126,9,9,9,126},{127,73,73,73,54},{62,65,65,65,65},
{127,65,65,65,62},{127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,121},
{127,8,8,8,127},{0,65,127,65,0},{48,64,65,63,1},{127,8,20,34,65},
{127,64,64,64,64},{127,2,12,2,127},{127,2,4,8,127},{62,65,65,65,62},
{127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},
{1,1,127,1,1},{63,64,64,64,63},{31,32,64,32,31},{127,32,24,32,127},
{99,20,8,20,99},{3,4,120,4,3},{97,81,73,69,67},{0,127,65,65,0},
{1,6,8,48,64},{0,65,65,127,0},{4,2,1,2,4},{64,64,64,64,64}};
static unsigned glyph(unsigned c){return c>='a'&&c<='z'?c-32:c>=32&&c<96?c:'?';}
static double measure(const char*s){int n=0;for(;*s;s++)n+=((unsigned char)*s&0xc0)!=0x80;return n*FONT_SIZE*.75;}
static void text(const char*s,double x,double y){double k=FONT_SIZE/8.;for(;*s;s++)if(((unsigned char)*s&0xc0)!=0x80){unsigned c=glyph((unsigned char)*s)-32;for(int b=0;b<7;b++)for(int a=0;a<5;){if(!(font[c][a]&(1u<<b))){a++;continue;}int p=a++;while(a<5&&(font[c][a]&(1u<<b)))a++;double l=roundi(x+p*k),t=roundi(y+b*k);block(l,t,HI(1,roundi(x+a*k)-l),HI(1,roundi(y+(b+1)*k)-t));}x+=6*k;}}
#ifndef NO_TOP
#define NO_TOP 0
#endif
static int opened,category=-1,selected=-1,mx,my;
static int resize_handle(int x,int y){static const unsigned char p[8][2]={{0,0},{1,0},{2,0},{2,1},{2,2},{1,2},{0,2},{0,1}};double best=1e100;int n=0;for(int i=0;i<8;i++){double dx=x-W*p[i][0]/2,dy=y-H*p[i][1]/2,d=dx*dx+dy*dy;if(d<best)best=d,n=i;}return n;}
static int ui_is_open(void){return opened;}
static void menu_close(void){opened=0;selected=-1;}
static int count(void){if(category<0)return 4;int n=1;for(int i=0;i<NOPT;i++)n+=o[i].g==category;return n;}
static int option(int row){for(int i=0;i<NOPT;i++)if(o[i].g==category&&!--row)return i;return -1;}
static double menuwidth(void){double w=measure("[X] SMOOTH SECONDS")+8;return LO(W-4,w);}
static int rowheight(void){return FONT_SIZE+5;}
static void place(int x,int y){mx=(int)HI(2,LO(x,W-menuwidth()-2));my=(int)HI(chrome+2,LO(y,H-count()*rowheight()-6));}
static int choose(int row){if(row<0||row>=count())return 1;if(category<0){if(row==3)quit();else category=row;selected=-1;place(mx,my);return 1;}if(row==0){category=-1;selected=-1;place(mx,my);return 1;}int i=option(row);if(i>=0&&!(i==TO&&NO_TOP)){V(i)^=1;apply(i);}return 1;}
static int ui_hover(int x,int y){if(!ui_is_open())return 0;int row=x>=mx&&x<mx+menuwidth()&&y>=my+2&&y<my+2+count()*rowheight()?(y-my-2)/rowheight():-1;if(row==selected)return 0;selected=row;return 1;}
static int ui_button(int button,int x,int y){if(button==3){opened^=1;category=-1;selected=-1;place(x,y);return 1;}if(button!=1)return 0;if(opened){if(x<mx||x>=mx+menuwidth()||y<my+2||y>=my+2+count()*rowheight())menu_close();else choose((y-my-2)/rowheight());return 1;}if(chrome&&y<chrome&&x>=W-12){quit();return 1;}return 0;}
static int ui_key(unsigned k){if(k=='\r')k=0xff0d;if(k==27)k=0xff1b;if(k==0xff1b){if(opened)menu_close();else quit();return 1;}if(k==QUIT_KEY||(k>='A'&&k<='Z'&&k+32==QUIT_KEY)){quit();return 1;}if(k==0xff67){opened=1;category=-1;selected=0;place((int)W/2,(int)H/2);return 1;}if(!opened)return 0;if(k==0xff52||k==0xff54){selected=selected<0?(k==0xff52?count()-1:0):(selected+(k==0xff54?1:count()-1))%count();return 1;}if(k==0xff51&&category>=0){category=-1;selected=0;place(mx,my);return 1;}if(k==0xff0d||k==0xff53)return choose(HI(0,selected));return 0;}
static void panel(void){unsigned bg=V(DK)?BACKGROUND:FOREGROUND,fg=V(DK)?FOREGROUND:BACKGROUND;int h=rowheight();double w=menuwidth();ink(fg);block(mx,my,w,count()*h+4);ink(bg);block(mx+1,my+1,w-2,count()*h+2);for(int row=0;row<count();row++){int y=my+3+row*h;if(row==selected){ink(fg);block(mx+2,y-1,w-4,h);ink(bg);}else ink(fg);if(category<0){text(row==3?"QUIT":groups[row],mx+4,y);if(row<3)text(">",mx+w-10,y);}else if(!row)text("< BACK",mx+4,y);else{int i=option(row);if(i==TO&&NO_TOP)ink(TICK_COLOR);text(V(i)?"[X]":"[ ]",mx+4,y);text(o[i].s,mx+4+measure("[X]"),y);}}}
static void render(void){ink(BACKGROUND);block(0,0,W,H);if(chrome){ink(V(DK)?TICK_COLOR:FOREGROUND);block(0,0,W,chrome);ink(BACKGROUND);text(TITLE,3,2);text("X",W-9,2);}paint();if(opened)panel();}
#endif

static void hand(double angle,double tail,double length,double width,unsigned color){if(width<=0)return;ink(color);angle*=TAU;double x=wave(angle)*r,y=cwav(angle)*r;stroke(cx-x*tail,cy+y*tail,cx+x*length,cy-y*length,width);}
static void label(struct tm*t,const char*format,int side){char s[128];if(!strftime(s,sizeof s,format,t))return;double n=measure(s);text(s,side<0?PADDING:side>0?W-PADDING-n:(W-n)/2,PADDING+chrome);}
static void paint(void){
 struct timespec ts;timespec_get(&ts,TIME_UTC);struct tm t=*localtime(&ts.tv_sec);ink(FOREGROUND);if(V(TI))label(&t,TIME_FORMAT,V(DA)?-1:0);if(V(DA))label(&t,DATE_FORMAT,V(TI)?1:0);
 double top=PADDING+chrome+((V(TI)||V(DA))?FONT_SIZE+HEADER_GAP:0);cx=W/2;cy=(top+H-PADDING)/2;r=HI(1,LO(W/2-PADDING,(H-PADDING-top)/2));if(!V(AN))return;
 double sn=wave(TAU/TICK_COUNT),cs=cwav(TAU/TICK_COUNT),x=0,y=-r;for(int i=0;i<TICK_COUNT;i++){int h=i%HOUR_EVERY==0;double f=1-(h?HOUR_TICK_LENGTH:TICK_LENGTH),w=h?HOUR_TICK_WIDTH:TICK_WIDTH;if(w>0){ink(h?HOUR_TICK_COLOR:TICK_COLOR);stroke(cx+x*f,cy+y*f,cx+x,cy+y,w);}double q=x*cs-y*sn;y=x*sn+y*cs;x=q;}
 double sec=t.tm_sec+(V(SM)?ts.tv_nsec/1e9:0),min=t.tm_min+sec/60,hour=t.tm_hour%12+min/60;
 hand(hour/12,HOUR_TAIL,HOUR_LENGTH,HOUR_WIDTH,HOUR_COLOR);hand(min/60,MINUTE_TAIL,MINUTE_LENGTH,MINUTE_WIDTH,MINUTE_COLOR);if(V(SE))hand(sec/60,SECOND_TAIL,SECOND_LENGTH,SECOND_WIDTH,SECOND_COLOR);
 if(HUB_RADIUS>0){ink(V(SE)?SECOND_COLOR:FOREGROUND);dot(cx,cy,HUB_RADIUS);}
}
