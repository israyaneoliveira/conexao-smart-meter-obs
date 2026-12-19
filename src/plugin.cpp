#include <obs-module.h>
#include <graphics/graphics.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <algorithm>
#include <chrono>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("conexao-smart-fwbe02", "pt-BR")

namespace {
struct Station {
    std::string port = "COM41";
    int baud = 115200;
    HANDLE serial = INVALID_HANDLE_VALUE;
    std::thread worker;
    std::atomic<bool> running{false};
    std::mutex mutex;
    int temperature1 = -1;
    int temperature2 = -1;
    int previousTemperature1 = -1;
    int previousTemperature2 = -1;
    int baselineTemperature1 = -1;
    int baselineTemperature2 = -1;
    std::chrono::steady_clock::time_point baselineTime = std::chrono::steady_clock::now();
    int activeIron = 1;
    gs_texture_t *texture = nullptr;
    static constexpr uint32_t width = 640, height = 260;
};
std::wstring wide(const std::string &s) {
    if (s.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0);
    std::wstring w(static_cast<size_t>(n),L'\0');
    MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,w.data(),n); w.resize(n? n-1:0); return w;
}
void parse_bytes(Station *s, const uint8_t *p, size_t n) {
    // Quadros de 22 bytes D1 01 observados no log Tera Term.
    // Ferro 1: bytes 8-9 (little-endian); Ferro 2: bytes 13-14 (little-endian).
    if (n != 22 || p[0] != 0xD1 || p[1] != 0x01) return;
    const int t1 = static_cast<int>(p[8] | (static_cast<unsigned>(p[9]) << 8));
    const int t2 = static_cast<int>(p[13] | (static_cast<unsigned>(p[14]) << 8));
    if (t1 > 600 || t2 > 600) return;
    std::lock_guard<std::mutex> lock(s->mutex);
    const auto now = std::chrono::steady_clock::now();
    s->temperature1 = t1;
    s->temperature2 = t2;

    // Detecta qual ponta está aquecendo pela subida real da temperatura.
    // A comparação usa uma janela de tempo para evitar oscilações de 1 grau.
    if (s->baselineTemperature1 < 0 || s->baselineTemperature2 < 0) {
        s->baselineTemperature1 = t1;
        s->baselineTemperature2 = t2;
        s->baselineTime = now;
    } else if (now - s->baselineTime >= std::chrono::milliseconds(1200)) {
        const int rise1 = t1 - s->baselineTemperature1;
        const int rise2 = t2 - s->baselineTemperature2;
        const bool heating1 = rise1 >= 2;
        const bool heating2 = rise2 >= 2;
        if (heating1 && heating2) {
            // Se ambas estiverem aquecendo, prioriza a temperatura mais alta.
            if (t1 > t2) s->activeIron = 1;
            else if (t2 > t1) s->activeIron = 2;
            // Em empate, mantém a última ponta identificada.
        } else if (heating1) {
            s->activeIron = 1;
        } else if (heating2) {
            s->activeIron = 2;
        }
        s->baselineTemperature1 = t1;
        s->baselineTemperature2 = t2;
        s->baselineTime = now;
    }
    s->previousTemperature1 = t1;
    s->previousTemperature2 = t2;
}
void reader(Station *s) {
    uint8_t b[512]; std::vector<uint8_t> pending;
    while (s->running.load()) {
        DWORD got=0;
        if (!ReadFile(s->serial,b,sizeof(b),&got,nullptr)) break;
        for (DWORD i=0;i<got;i++) {
            pending.push_back(b[i]);
            while (pending.size()>=22) {
                auto it=std::find(pending.begin(),pending.end(),0xD1);
                if (it!=pending.begin()) { if(it==pending.end()) pending.clear(); else pending.erase(pending.begin(),it); }
                if (pending.size()<22) break;
                if (pending[1]==0x01) { parse_bytes(s,pending.data(),22); pending.erase(pending.begin(),pending.begin()+22); }
                else pending.erase(pending.begin());
            }
            if (pending.size()>1024) pending.clear();
        }
    }
}
bool connect_serial(Station *s) {
    std::string dev=s->port; if(dev.rfind("\\\\.\\",0)!=0) dev="\\\\.\\"+dev;
    auto wd=wide(dev);
    s->serial=CreateFileW(wd.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(s->serial==INVALID_HANDLE_VALUE) return false;
    DCB d{}; d.DCBlength=sizeof(d);
    if(!GetCommState(s->serial,&d)){CloseHandle(s->serial);s->serial=INVALID_HANDLE_VALUE;return false;}
    d.BaudRate=s->baud; d.ByteSize=8; d.Parity=NOPARITY; d.StopBits=ONESTOPBIT;
    if(!SetCommState(s->serial,&d)){CloseHandle(s->serial);s->serial=INVALID_HANDLE_VALUE;return false;}
    COMMTIMEOUTS tm{}; tm.ReadIntervalTimeout=30; tm.ReadTotalTimeoutConstant=100; tm.ReadTotalTimeoutMultiplier=5; SetCommTimeouts(s->serial,&tm);
    s->running=true; s->worker=std::thread(reader,s); return true;
}
void disconnect(Station *s) {
    s->running=false; if(s->serial!=INVALID_HANDLE_VALUE) CancelIoEx(s->serial,nullptr);
    if(s->worker.joinable()) s->worker.join();
    if(s->serial!=INVALID_HANDLE_VALUE){CloseHandle(s->serial);s->serial=INVALID_HANDLE_VALUE;}
}
void *create(obs_data_t *settings, obs_source_t *) {
    auto *s=new Station(); const char *p=obs_data_get_string(settings,"port"); if(p&&*p)s->port=p;
    int64_t baud=obs_data_get_int(settings,"baud"); if(baud>0)s->baud=static_cast<int>(baud);
    connect_serial(s); return s;
}
void destroy(void *data){auto*s=static_cast<Station*>(data);if(!s)return;disconnect(s);if(s->texture){obs_enter_graphics();gs_texture_destroy(s->texture);obs_leave_graphics();}delete s;}
void update(void *data,obs_data_t *settings){auto*s=static_cast<Station*>(data);disconnect(s);const char*p=obs_data_get_string(settings,"port");s->port=(p&&*p)?p:"COM41";auto b=obs_data_get_int(settings,"baud");s->baud=b>0?static_cast<int>(b):115200;{std::lock_guard<std::mutex>l(s->mutex);s->temperature1=-1; s->temperature2=-1; s->baselineTemperature1=-1; s->baselineTemperature2=-1; s->activeIron=1;}connect_serial(s);}
void defaults(obs_data_t *s){obs_data_set_default_string(s,"port","COM41");obs_data_set_default_int(s,"baud",115200);}
obs_properties_t *properties(void*){auto*p=obs_properties_create();obs_properties_add_text(p,"port","Porta serial (ex.: COM41)",OBS_TEXT_DEFAULT);auto*b=obs_properties_add_list(p,"baud","Velocidade",OBS_COMBO_TYPE_LIST,OBS_COMBO_FORMAT_INT);obs_property_list_add_int(b,"115200",115200);obs_property_list_add_int(b,"9600",9600);return p;}
void draw_glow_text(HDC dc, const std::wstring &text, int x, int y, HFONT font, COLORREF core, COLORREF glow) {
    auto old = SelectObject(dc, font);
    // Contorno escuro fino para dar contraste, seguido do halo neon do A9.
    // Desenha o contorno antes do brilho e do preenchimento principal.
    SetTextColor(dc, RGB(14, 14, 14));
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            if (dx || dy) TextOutW(dc, x + dx, y + dy, text.c_str(), (int)text.size());
        }
    }
    // Camadas suaves para reproduzir o halo neon do painel A9.
    SetTextColor(dc, glow);
    for (int dy = -3; dy <= 3; dy += 3) {
        for (int dx = -3; dx <= 3; dx += 3) {
            if (dx || dy) TextOutW(dc, x + dx, y + dy, text.c_str(), (int)text.size());
        }
    }
    SetTextColor(dc, core);
    TextOutW(dc, x, y, text.c_str(), (int)text.size());
    SelectObject(dc, old);
}
void render(void *data, gs_effect_t*) {
    auto *s = static_cast<Station*>(data);
    int selectedTemp = -1;
    {
        std::lock_guard<std::mutex> lock(s->mutex);
        selectedTemp = (s->activeIron == 2) ? s->temperature2 : s->temperature1;
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = Station::width;
    bi.bmiHeader.biHeight = -static_cast<LONG>(Station::height);
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    void *bits = nullptr;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bm || !bits) { DeleteDC(dc); return; }
    HGDIOBJ oldBitmap = SelectObject(dc, bm);
    std::memset(bits, 0, Station::width * Station::height * 4);

    // Painel fumê arredondado, com contorno claro fino no mesmo padrão visual do A9.
    HBRUSH panelBrush = CreateSolidBrush(RGB(22, 22, 24));
    HPEN panelPen = CreatePen(PS_SOLID, 2, RGB(35, 255, 35));
    HGDIOBJ oldBrush = SelectObject(dc, panelBrush);
    HGDIOBJ oldPen = SelectObject(dc, panelPen);
    RoundRect(dc, 8, 8, Station::width - 8, Station::height - 8, 58, 58);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(panelBrush);
    DeleteObject(panelPen);

    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_LEFT | TA_TOP);

    // Uma única linha, com a fonte em negrito e itálico solicitada.
    HFONT labelFont = CreateFontW(70, 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Bahnschrift");
    HFONT valueFont = CreateFontW(70, 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Bahnschrift");
    const std::wstring label = L"F. SOLDA:";
    const bool inRange = selectedTemp >= 371 && selectedTemp <= 389;
    const std::wstring value = inRange ? std::to_wstring(selectedTemp) + L"°C" : L"-----";
    SIZE labelSize{};
    HGDIOBJ previousFont = SelectObject(dc, labelFont);
    GetTextExtentPoint32W(dc, label.c_str(), (int)label.size(), &labelSize);
    SelectObject(dc, previousFont);
    const int valueX = 320 + (labelSize.cx + 14) / 2 - labelSize.cx;
    const int labelX = 320 - (labelSize.cx + 14 + 170) / 2;
    draw_glow_text(dc, label, labelX, 96, labelFont, RGB(245,247,250), RGB(35,35,35));
    if (inRange)
        draw_glow_text(dc, value, valueX, 96, valueFont, RGB(255,45,25), RGB(36,8,4));
    else
        draw_glow_text(dc, value, valueX, 96, valueFont, RGB(35,255,35), RGB(5,36,5));

    GdiFlush();
    auto *src = static_cast<uint8_t*>(bits);
    std::vector<uint8_t> pixels(Station::width * Station::height * 4);
    for (size_t i = 0; i < static_cast<size_t>(Station::width) * Station::height; ++i) {
        uint8_t b = src[i*4], g = src[i*4+1], r = src[i*4+2];
        pixels[i*4] = b; pixels[i*4+1] = g; pixels[i*4+2] = r;
        const uint8_t peak = std::max({b, g, r});
        pixels[i*4+3] = (peak > 0 && peak <= 18) ? 190 : peak;
    }
    SelectObject(dc, oldBitmap);
    DeleteObject(labelFont); DeleteObject(valueFont);
    DeleteObject(bm); DeleteDC(dc);
    if (s->texture) { gs_texture_destroy(s->texture); s->texture = nullptr; }
    const uint8_t *planes[1] = { pixels.data() };
    s->texture = gs_texture_create(Station::width, Station::height, GS_BGRA, 1, planes, 0);
    if (s->texture) obs_source_draw(s->texture, 0, 0, Station::width, Station::height, false);
}
uint32_t width(void*){return Station::width;}uint32_t height(void*){return Station::height;}const char*name(void*){return "Conexão Smart - Estação FW-BE02 (teste)";}
}
bool obs_module_load(void){static obs_source_info i{};i.id="conexao_smart_fwbe02";i.type=OBS_SOURCE_TYPE_INPUT;i.output_flags=OBS_SOURCE_VIDEO;i.get_name=name;i.create=create;i.destroy=destroy;i.update=update;i.get_defaults=defaults;i.get_properties=properties;i.video_render=render;i.get_width=width;i.get_height=height;obs_register_source(&i);return true;}
