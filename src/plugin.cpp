#include <obs-module.h>
#include <windows.h>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <sstream>
#include <iomanip>
#include <algorithm>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("conexao-smart-meter", "pt-BR")
MODULE_EXPORT const char *obs_module_description(void) {
    return "Fonte transparente para multimetro JTX A9 - Conexao Smart.";
}

struct Meter {
    obs_source_t *source{};
    std::string port{"COM3"};
    int baud{115200};
    std::string mode{"auto"};
    HANDLE serial{INVALID_HANDLE_VALUE};
    std::thread worker;
    std::atomic<bool> running{false};
    std::mutex lock;
    std::string line;
    std::string display{"OPEN"};
    std::string scale;
    bool measuring{false};
    gs_texture_t *texture{};
    uint8_t *pixels{};
    uint32_t width{900}, height{180};
    uint64_t last_draw{0};
};

static std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0);
    std::wstring w(n? n-1:0,L'\0');
    if(n) MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,w.data(),n);
    return w;
}
static DWORD baud_value(int b) {
    switch(b){case 9600:return CBR_9600;case 19200:return CBR_19200;case 38400:return CBR_38400;case 57600:return CBR_57600;case 230400:return 230400;default:return CBR_115200;}
}
static void set_display(Meter *m,const std::string &value,const std::string &scale,bool active) {
    std::lock_guard<std::mutex> g(m->lock);
    m->display=value; m->scale=scale; m->measuring=active;
}
static bool parse_packet(Meter *m,const std::string &raw) {
    if(raw.size()>256) return false;
    std::string s=raw;
    while(!s.empty() && (s.back()=='\r'||s.back()=='\n'||s.back()==' '))s.pop_back();
    if(s.size()<4 || s[2]!='\'')return false;
    std::string prefix=s.substr(0,2), payload=s.substr(3);
    std::istringstream in(payload); std::vector<std::string> t; std::string x;
    while(in>>x)t.push_back(x);
    auto num=[](const std::string& a,double& v){try{size_t n;v=std::stod(a,&n);return n==a.size();}catch(...){return false;}};
    double a=0,b=0,c=0; std::ostringstream out; out<<std::fixed<<std::setprecision(3);
    if(prefix=="qc" && t.size()>=2 && (m->mode=="auto"||m->mode=="vi")){
        if(!num(t[0],a)||!num(t[1],b))return false;
        // Protocolo documentado no VirtualMultimeter: token 0 corrente, token 1 tensão.
        out<<b<<" V   "<<a<<" A"; set_display(m,out.str(),"V⎓  A⎓",true); return true;
    }
    if(prefix=="dv" && t.size()>=1 && (m->mode=="auto"||m->mode=="volt")){
        if(!num(t[0],a))return false;
        out<<a<<" V"; set_display(m,out.str(),"V⎓ / V~",true); return true;
    }
    if(prefix=="zd" && (t.size()==1||t.size()==7) && (m->mode=="auto"||m->mode=="diode")){
        if(!num(t[0],a))return false;
        out<<a<<" V"; set_display(m,out.str(),"◁|  DIODO",true); return true;
    }
    if(prefix=="db" && (t.size()==3||t.size()==4||t.size()==6) && (m->mode=="auto"||m->mode=="power")){
        if(!num(t[0],a)||!num(t[1],b)||!num(t[2],c))return false;
        out<<b<<" V   "<<a<<" A   "<<(t.size()==6?c:a*b)<<" W";
        set_display(m,out.str(),"V⎓  A⎓  W",true); return true;
    }
    return false;
}
static void serial_loop(Meter *m) {
    std::string pending;
    char buf[128];
    while(m->running.load()){
        DWORD got=0;
        if(!ReadFile(m->serial,buf,sizeof(buf),&got,nullptr)){break;}
        for(DWORD i=0;i<got;i++){
            if(buf[i]=='\n'){parse_packet(m,pending);pending.clear();}
            else if(pending.size()<256)pending.push_back(buf[i]);
            else pending.clear();
        }
    }
    set_display(m,"OPEN","",false);
}
static bool open_serial(Meter *m) {
    std::string path=m->port;
    if(path.rfind("\\\\.\\",0)!=0)path="\\\\.\\"+path;
    std::wstring w=widen(path);
    m->serial=CreateFileW(w.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
    if(m->serial==INVALID_HANDLE_VALUE)return false;
    DCB dcb{}; dcb.DCBlength=sizeof(dcb);
    if(!GetCommState(m->serial,&dcb)){CloseHandle(m->serial);m->serial=INVALID_HANDLE_VALUE;return false;}
    dcb.BaudRate=baud_value(m->baud);dcb.ByteSize=8;dcb.Parity=NOPARITY;dcb.StopBits=ONESTOPBIT;
    if(!SetCommState(m->serial,&dcb)){CloseHandle(m->serial);m->serial=INVALID_HANDLE_VALUE;return false;}
    COMMTIMEOUTS to{};to.ReadIntervalTimeout=50;to.ReadTotalTimeoutConstant=100;to.ReadTotalTimeoutMultiplier=10;SetCommTimeouts(m->serial,&to);
    m->running=true;
    m->worker=std::thread(serial_loop,m);
    return true;
}
static const char *mode_names[]={"Automático","Tensão","Diodo","Tensão + corrente","Potência"};
static const char *mode_ids[]={"auto","volt","diode","vi","power"};
static void *create(obs_data_t *settings,obs_source_t *source) {
    auto *m=new Meter();m->source=source;
    const char *p=obs_data_get_string(settings,"port");if(p&&*p)m->port=p;
    m->baud=(int)obs_data_get_int(settings,"baud");
    const char *md=obs_data_get_string(settings,"mode");if(md&&*md)m->mode=md;
    if(!open_serial(m))set_display(m,"OPEN","",false);
    return m;
}
static void destroy(void *data) {
    auto *m=(Meter*)data;m->running=false;
    if(m->serial!=INVALID_HANDLE_VALUE){CancelIoEx(m->serial,nullptr);CloseHandle(m->serial);m->serial=INVALID_HANDLE_VALUE;}
    if(m->worker.joinable())m->worker.join();
    if(m->texture)gs_texture_destroy(m->texture);
    bfree(m->pixels);delete m;
}
static void update(void *data,obs_data_t *settings) {
    auto *m=(Meter*)data;m->running=false;
    if(m->serial!=INVALID_HANDLE_VALUE){CancelIoEx(m->serial,nullptr);CloseHandle(m->serial);m->serial=INVALID_HANDLE_VALUE;}
    if(m->worker.joinable())m->worker.join();
    const char *p=obs_data_get_string(settings,"port");m->port=p?p:"COM3";
    m->baud=(int)obs_data_get_int(settings,"baud");
    const char *md=obs_data_get_string(settings,"mode");m->mode=md?md:"auto";
    set_display(m,"OPEN","",false);open_serial(m);
}
static void get_defaults(obs_data_t *s){obs_data_set_default_string(s,"port","COM3");obs_data_set_default_int(s,"baud",115200);obs_data_set_default_string(s,"mode","auto");}
static obs_properties_t *get_properties(void *data) {
    obs_properties_t *p=obs_properties_create();
    obs_properties_add_text(p,"port","Porta serial (ex.: COM3)",OBS_TEXT_DEFAULT);
    obs_property_t *b=obs_properties_add_list(p,"baud","Velocidade",OBS_COMBO_TYPE_LIST,OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(b,"115200",115200);obs_property_list_add_int(b,"9600",9600);obs_property_list_add_int(b,"230400",230400);
    obs_property_t *md=obs_properties_add_list(p,"mode","Escala",OBS_COMBO_TYPE_LIST,OBS_COMBO_FORMAT_STRING);
    for(int i=0;i<5;i++)obs_property_list_add_string(md,mode_names[i],mode_ids[i]);
    return p;
}
static void render(void *data,gs_effect_t *effect) {
    auto *m=(Meter*)data;
    if(!m->pixels){m->pixels=(uint8_t*)bzalloc(m->width*m->height*4);}
    memset(m->pixels,0,m->width*m->height*4);
    std::string value,scale;bool active;
    {std::lock_guard<std::mutex> g(m->lock);value=m->display;scale=m->scale;active=m->measuring;}
    HDC dc=CreateCompatibleDC(nullptr);BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=m->width;bi.bmiHeader.biHeight=-(LONG)m->height;bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
    void *bits=nullptr;HBITMAP bmp=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);HGDIOBJ old=SelectObject(dc,bmp);
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,active?RGB(255,55,55):RGB(48,235,112));
    HFONT font=CreateFontW(58,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Arial");
    HGDIOBJ oldf=SelectObject(dc,font);std::wstring w=widen(value);TextOutW(dc,10,10,w.c_str(),(int)w.size());
    SelectObject(dc,oldf);DeleteObject(font);SetTextColor(dc,active?RGB(255,90,90):RGB(48,235,112));
    HFONT small=CreateFontW(25,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Arial");oldf=SelectObject(dc,small);
    std::wstring ws=widen(scale);TextOutW(dc,12,100,ws.c_str(),(int)ws.size());SelectObject(dc,oldf);DeleteObject(small);
    GdiFlush();
    // GDI não preenche o canal alfa do DIB. Construímos alfa a partir da
    // intensidade dos pixels para manter o fundo totalmente transparente.
    const uint8_t *srcPixels=(const uint8_t*)bits;
    for(size_t i=0;i<(size_t)m->width*m->height;i++){
        uint8_t b=srcPixels[i*4],g=srcPixels[i*4+1],r=srcPixels[i*4+2];
        m->pixels[i*4]=b; m->pixels[i*4+1]=g; m->pixels[i*4+2]=r;
        m->pixels[i*4+3]=(uint8_t)std::max({(int)b,(int)g,(int)r});
    }
    SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);
    if(m->texture)gs_texture_destroy(m->texture);
    m->texture=gs_texture_create(m->width,m->height,GS_BGRA,1,(const uint8_t**)&m->pixels,GS_DYNAMIC);
    if(m->texture){gs_effect_t *e=obs_get_base_effect(OBS_EFFECT_DEFAULT);while(gs_effect_loop(e,"Draw"))gs_draw_sprite(m->texture,0,m->width,m->height);}
}
static uint32_t get_width(void*){return 900;}static uint32_t get_height(void*){return 180;}
static obs_source_info info={};
bool obs_module_load(void) {
    info.id="conexao_smart_meter_source";info.type=OBS_SOURCE_TYPE_INPUT;info.output_flags=OBS_SOURCE_VIDEO;
    info.get_name=[](void*){return "Conexão Smart Meter (JTX A9)";};
    info.create=create;info.destroy=destroy;info.update=update;info.get_defaults=get_defaults;info.get_properties=get_properties;
    info.video_render=render;info.get_width=get_width;info.get_height=get_height;
    obs_register_source(&info);return true;
}
