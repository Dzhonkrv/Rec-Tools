// Grabadora Ligera (C++): ventana dibujada con Direct2D y animaciones.
#include "compresor.h"
#include "ui.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <dwmapi.h>
using std::max;
using std::min;
#include <functional>

bool gSinAnimaciones = false;

namespace {

const Color kFondo(255, 14, 15, 19), kTarjeta(255, 23, 25, 32), kCampo(255, 35, 38, 49), kCampoH(255, 46, 50, 64), kTexto(255, 236, 237, 242),
    kGris(255, 139, 144, 160), kAcento(255, 124, 108, 255), kAcento2(255, 165, 120, 255), kRojo(255, 255, 77, 103), kRojo2(255, 255, 122, 89), kVerde(255, 62, 214, 152);

enum Tipo { BOTON, GRABAR, INTERRUPTOR, SEGMENTOS, LISTA, DESLIZADOR, TECLA };

struct Control {
    Tipo tipo; RectF r; std::wstring texto;
    std::vector<std::wstring> items;
    int valor = 0;
    bool activo = true, bloqueable = true;
    Resorte hover{24}, press{42, 0.75f}, pos{24, 0.82f}, cola{15}, activa{16}, giro{22, 0.85f};
    std::function<void()> alCambiar, alAbrir;
};

enum { PANTALLA, FPS, CALIDAD, FORMATO, CURSOR, CARPETA, JUEGO, I_JUEGO, V_JUEGO, I_EQUIPO, V_EQUIPO, I_MIC, V_MIC, MIC, SEPARADAS, GRABA, ABRIR, REDUCIR, T_INICIO, T_FIN, LLENAR, TOTAL };

HWND hwnd;
float S = 1;
Control C[TOTAL];
int sobre = -1, pulsado = -1, abierto = -1, filaSobre = -1, desplaz = 0;
int menu = -1;                               // lista que se ve (sigue visible mientras se cierra)
Resorte menuA(26), filaPos(34, 0.9f), filaA(28), modo(13), barra(9), barraA(12), anchoBoton(20), espera(18);
float nivel[3] = {0, 0, 0}, nivelMeta[3] = {0, 0, 0};
float onda = 1, reloj = 0, entrada = 0;      // segundos
PointF origenOnda;
TextoVivo txtEstado, txtBoton;
Lienzo L;
bool animando = false, modal = false;
long long ultimoCuadro = 0;
std::vector<Pantalla> pantallas;
std::vector<Mic> mics;
std::vector<DWORD> juegos;
std::wstring carpeta, estado = L"Listo para grabar.";
std::unique_ptr<Sesion> sesion;
bool grabando = false, ocupado = false, cerrarAlTerminar = false;
ULONGLONG inicioGrab = 0;
Compresor compresor;
int atajo[2] = {VK_F9, VK_F9};   // iniciar y detener: modificadores << 8 | tecla
int capturando = -1;             // 0 o 1 mientras se espera la tecla nueva

std::wstring ArchivoAjustes() {
    wchar_t p[MAX_PATH] = L"";
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p);
    return std::wstring(p) + L"\\GrabadoraLigeraCpp.ini";
}

void Animar() { animando = true; }
void Pintar() { InvalidateRect(hwnd, nullptr, FALSE); }

// ---------- Atajos ----------
bool TeclaValida(int a) {
    int vk = a & 0xFF, mod = a >> 8;
    if (a <= 0 || mod > 7 || vk < 8) return false;
    if (vk == VK_ESCAPE || (vk >= VK_SHIFT && vk <= VK_MENU) || (vk >= VK_LSHIFT && vk <= VK_RMENU) || vk == VK_LWIN || vk == VK_RWIN) return false;
    if (vk == VK_F4 && (mod & MOD_ALT)) return false;
    // Letras, números y teclas de escribir necesitan Ctrl o Alt: si no, dejarían de funcionar en todo Windows.
    bool suelta = (vk >= VK_F1 && vk <= VK_F24) || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) || vk == VK_INSERT || vk == VK_PAUSE || vk == VK_SCROLL ||
                  vk == VK_SNAPSHOT || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT || (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2);
    return suelta || (mod & (MOD_CONTROL | MOD_ALT));
}

std::wstring NombreAtajo(int a) {
    int vk = a & 0xFF, mod = a >> 8;
    std::wstring s;
    if (mod & MOD_CONTROL) s += L"Ctrl + ";
    if (mod & MOD_ALT) s += L"Alt + ";
    if (mod & MOD_SHIFT) s += L"Mayús + ";
    if (vk >= VK_F1 && vk <= VK_F24) return s + L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return s + L"Num " + std::to_wstring(vk - VK_NUMPAD0);
    if (vk == VK_PAUSE) return s + L"Pausa";
    if (vk == VK_SNAPSHOT) return s + L"Impr Pant";
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return s + (wchar_t)vk;
    UINT sc = MapVirtualKeyW(vk, 0 /* MAPVK_VK_TO_VSC */);
    bool ext = (vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE || vk == VK_DIVIDE;
    wchar_t n[64] = L"";
    if (!sc || !GetKeyNameTextW((LONG)(sc << 16) | (ext ? 1 << 24 : 0), n, 64)) return s + L"Tecla " + std::to_wstring(vk);
    return s + n;
}

void TextosAtajos() {
    C[T_INICIO].texto = NombreAtajo(atajo[0]);
    C[T_FIN].texto = NombreAtajo(atajo[1]);
    C[GRABA].texto = grabando ? L"Detener   " + C[T_FIN].texto : L"Grabar   " + C[T_INICIO].texto;
}

void SoltarAtajos() { UnregisterHotKey(hwnd, 1); UnregisterHotKey(hwnd, 2); }
// Devuelve 0 si todo salió bien, o cuál de los dos (1 o 2) está ocupado por otro programa.
int RegistrarAtajos() {
    SoltarAtajos();
    int falla = 0;
    for (int i = 0; i < 2; i++) {
        if (i == 1 && atajo[1] == atajo[0]) break;   // la misma tecla inicia y detiene
        if (!RegisterHotKey(hwnd, i + 1, (atajo[i] >> 8) | 0x4000 /* sin repetición */, atajo[i] & 0xFF) && !falla) falla = i + 1;
    }
    return falla;
}

void CancelarCaptura() {
    if (capturando < 0) return;
    capturando = -1;
    RegistrarAtajos();
    Animar();
}

void Guardar();
void TeclaCapturada(int vk) {
    if ((vk >= VK_SHIFT && vk <= VK_MENU) || vk == VK_LWIN || vk == VK_RWIN) return;  // falta la tecla principal
    if (vk == VK_ESCAPE) { CancelarCaptura(); estado = L"Atajo sin cambios."; return; }
    int mod = (GetKeyState(VK_CONTROL) < 0 ? MOD_CONTROL : 0) | (GetKeyState(VK_MENU) < 0 ? MOD_ALT : 0) | (GetKeyState(VK_SHIFT) < 0 ? MOD_SHIFT : 0);
    int nuevo = mod << 8 | vk;
    if (!TeclaValida(nuevo)) { estado = L"Esa tecla sola no sirve porque dejaría de escribir. Combínala con Ctrl o Alt, o usa F1 a F11."; Pintar(); return; }
    int i = capturando, antes = atajo[i];
    capturando = -1;
    atajo[i] = nuevo;
    if (RegistrarAtajos() == i + 1) {
        atajo[i] = antes;
        RegistrarAtajos();
        estado = NombreAtajo(nuevo) + L" ya lo usa otro programa. Elige otro atajo.";
    } else {
        estado = atajo[0] == atajo[1] ? NombreAtajo(nuevo) + L" inicia y detiene la grabación."
                                      : NombreAtajo(atajo[0]) + L" inicia y " + NombreAtajo(atajo[1]) + L" detiene la grabación.";
        Guardar();
    }
    TextosAtajos();
    Animar();
}

void Guardar() {
    std::wstring f = ArchivoAjustes();
    const int ids[] = {PANTALLA, FPS, CALIDAD, FORMATO, CURSOR, I_JUEGO, V_JUEGO, I_EQUIPO, V_EQUIPO, I_MIC, V_MIC, SEPARADAS, REDUCIR, LLENAR};
    for (int i : ids) WritePrivateProfileStringW(L"a", std::to_wstring(i).c_str(), std::to_wstring(C[i].valor).c_str(), f.c_str());
    WritePrivateProfileStringW(L"a", L"iniciar", std::to_wstring(atajo[0]).c_str(), f.c_str());
    WritePrivateProfileStringW(L"a", L"detener", std::to_wstring(atajo[1]).c_str(), f.c_str());
    WritePrivateProfileStringW(L"a", L"carpeta", carpeta.c_str(), f.c_str());
    if (C[MIC].valor < (int)mics.size()) WritePrivateProfileStringW(L"a", L"mic", mics[C[MIC].valor].id.c_str(), f.c_str());
}

void Cargar() {
    std::wstring f = ArchivoAjustes();
    const int ids[] = {PANTALLA, FPS, CALIDAD, FORMATO, CURSOR, I_JUEGO, V_JUEGO, I_EQUIPO, V_EQUIPO, I_MIC, V_MIC, SEPARADAS, REDUCIR, LLENAR};
    for (int i : ids) {
        int v = (int)GetPrivateProfileIntW(L"a", std::to_wstring(i).c_str(), C[i].valor, f.c_str());
        int tope = C[i].tipo == DESLIZADOR ? 200 : C[i].tipo == INTERRUPTOR ? 1 : (int)C[i].items.size() - 1;
        C[i].valor = max(0, min(v, tope));
    }
    atajo[0] = (int)GetPrivateProfileIntW(L"a", L"iniciar", VK_F9, f.c_str());
    atajo[1] = (int)GetPrivateProfileIntW(L"a", L"detener", VK_F9, f.c_str());
    for (int& a : atajo) if (!TeclaValida(a)) a = VK_F9;
    wchar_t b[600];
    GetPrivateProfileStringW(L"a", L"carpeta", carpeta.c_str(), b, 600, f.c_str());
    carpeta = b;
    GetPrivateProfileStringW(L"a", L"mic", L"", b, 600, f.c_str());
    for (size_t i = 0; i < mics.size(); i++) if (mics[i].id == b) C[MIC].valor = (int)i;
}

BOOL CALLBACK PorVentana(HWND w, LPARAM) {
    wchar_t t[200], exe[MAX_PATH] = L"";
    if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER) || !GetWindowTextW(w, t, 200)) return TRUE;
    if (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    for (DWORD p : juegos) if (p == pid) return TRUE;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) { DWORD n = MAX_PATH; QueryFullProcessImageNameW(h, 0, exe, &n); CloseHandle(h); }
    std::wstring nombre = exe;
    size_t a = nombre.find_last_of(L'\\');
    if (a != std::wstring::npos) nombre = nombre.substr(a + 1);
    if (nombre == L"explorer.exe") return TRUE;
    juegos.push_back(pid);
    C[JUEGO].items.push_back(nombre.empty() ? std::wstring(t) : nombre + L" - " + t);
    return TRUE;
}

void ActualizarJuego() { C[I_JUEGO].activo = C[JUEGO].valor > 0; }

void LlenarJuegos() {
    DWORD elegido = C[JUEGO].valor > 0 ? juegos[C[JUEGO].valor] : 0;
    juegos = {0};
    C[JUEGO].items = {L"Ninguno (todo el sonido junto)"};
    EnumWindows(PorVentana, 0);
    C[JUEGO].valor = 0;
    for (size_t i = 1; i < juegos.size(); i++) if (juegos[i] == elegido) C[JUEGO].valor = (int)i;
    ActualizarJuego();
}

void ElegirCarpeta() {
    Com<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog, (void**)d.put()))) return;
    d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (FAILED(d->Show(hwnd))) return;
    Com<IShellItem> it; PWSTR p = nullptr;
    if (SUCCEEDED(d->GetResult(it.put())) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { carpeta = p; CoTaskMemFree(p); Guardar(); }
}

void Bloquear(bool si) {
    for (int i = 0; i < TOTAL; i++)
        if (C[i].bloqueable) C[i].activo = !si;
    if (!si) { ActualizarJuego(); C[I_MIC].activo = C[MIC].activo = !mics.empty(); }
}

void AgregarPista(Fuente t, const wchar_t* titulo, int control, DWORD pid, const std::wstring& disp) {
    auto p = std::make_unique<Pista>();
    p->tipo = t; p->titulo = titulo; p->pid = pid; p->dispositivo = disp;
    p->volumen = C[control].valor;
    sesion->pistas.push_back(std::move(p));
}

int ControlDe(const Pista& p) { return p.titulo == L"Juego" ? V_JUEGO : p.titulo == L"Equipo" ? V_EQUIPO : V_MIC; }

void Alternar() {
    if (grabando) {
        if (ocupado) return;
        ocupado = true; C[GRABA].activo = false;
        estado = L"Guardando el video...";
        sesion->parar = true;
        Pintar();
        return;
    }
    if (ocupado || pantallas.empty()) return;
    abierto = -1;
    sesion = std::make_unique<Sesion>();
    Ajustes& a = sesion->aj;
    a.pantalla = pantallas[C[PANTALLA].valor];
    a.fps = C[FPS].valor == 0 ? 30 : C[FPS].valor == 1 ? 60 : 120;
    a.calidad = C[CALIDAD].valor;
    a.hevc = C[FORMATO].valor == 1;
    a.cursor = C[CURSOR].valor != 0;
    a.llenar = C[LLENAR].valor != 0;
    a.pistasSeparadas = C[SEPARADAS].valor != 0;
    a.carpeta = carpeta;
    DWORD juego = C[JUEGO].valor > 0 ? juegos[C[JUEGO].valor] : 0;
    if (juego && C[I_JUEGO].valor) AgregarPista(Fuente::SoloProceso, L"Juego", V_JUEGO, juego, L"");
    if (C[I_EQUIPO].valor) AgregarPista(Fuente::MenosProceso, L"Equipo", V_EQUIPO, juego ? juego : GetCurrentProcessId(), L"");
    if (C[I_MIC].valor && !mics.empty()) AgregarPista(Fuente::Microfono, L"Microfono", V_MIC, 0, mics[C[MIC].valor].id);
    Guardar();
    ocupado = true;
    CancelarCaptura();
    compresor.pausa = true;   // que reducir un video anterior no le quite fuerza a esta grabación
    Bloquear(true); C[GRABA].activo = false;
    estado = L"Preparando...";
    sesion->Iniciar(hwnd);
    SetTimer(hwnd, 2, 50, nullptr);
    Pintar();
}

// Restos de una reducción interrumpida (los originales nunca llevan ese nombre).
void LimpiarTemporales() {
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW((carpeta + L"\\Grabacion *" + SUFIJO_TEMP + L"*.mp4").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do DeleteFileW((carpeta + L"\\" + d.cFileName).c_str()); while (FindNextFileW(h, &d));
    FindClose(h);
}

void Crear() {
    auto pon = [](int id, Tipo t, float x, float y, float w, float h, const wchar_t* txt = L"") {
        C[id].tipo = t; C[id].r = RectF(x, y, w, h); C[id].texto = txt;
    };
    pon(PANTALLA, LISTA, 36, 134, 328, 32);
    pon(FPS, SEGMENTOS, 36, 196, 328, 32);
    pon(CALIDAD, SEGMENTOS, 36, 258, 328, 32);
    pon(FORMATO, SEGMENTOS, 36, 320, 328, 32);
    pon(CURSOR, INTERRUPTOR, 36, 368, 150, 26, L"Mostrar cursor");
    pon(LLENAR, INTERRUPTOR, 196, 368, 168, 26, L"Llenar la pantalla");
    pon(CARPETA, BOTON, 282, 426, 82, 28, L"Cambiar");
    pon(JUEGO, LISTA, 416, 134, 328, 32);
    pon(I_JUEGO, INTERRUPTOR, 416, 176, 240, 26, L"Juego");
    pon(V_JUEGO, DESLIZADOR, 409, 204, 342, 20);
    pon(I_EQUIPO, INTERRUPTOR, 416, 240, 240, 26, L"Equipo (lo demás)");
    pon(V_EQUIPO, DESLIZADOR, 409, 268, 342, 20);
    pon(I_MIC, INTERRUPTOR, 416, 304, 240, 26, L"Micrófono");
    pon(V_MIC, DESLIZADOR, 409, 332, 342, 20);
    pon(MIC, LISTA, 416, 370, 328, 32);
    pon(SEPARADAS, INTERRUPTOR, 416, 426, 328, 28, L"Guardar pistas separadas (WAV)");
    pon(T_INICIO, TECLA, 36, 528, 156, 32);
    pon(T_FIN, TECLA, 208, 528, 156, 32);
    pon(REDUCIR, INTERRUPTOR, 416, 510, 328, 26, L"Reducir el tamaño al terminar");
    pon(GRABA, GRABAR, 20, 588, 740, 50);
    pon(ABRIR, BOTON, 630, 647, 130, 28, L"Abrir mis videos");
    C[V_JUEGO].bloqueable = C[V_EQUIPO].bloqueable = C[V_MIC].bloqueable = C[GRABA].bloqueable = C[ABRIR].bloqueable = false;

    pantallas = ListarPantallas();
    for (size_t i = 0; i < pantallas.size(); i++)
        C[PANTALLA].items.push_back(L"Pantalla " + std::to_wstring(i + 1) + L"  ·  " + std::to_wstring(pantallas[i].ancho) + L" x " + std::to_wstring(pantallas[i].alto));
    C[FPS].items = {L"30 FPS", L"60 FPS", L"120 FPS"}; C[FPS].valor = 1;
    C[CALIDAD].items = {L"Máxima", L"Alta", L"Ligera"}; C[CALIDAD].valor = 1;
    C[FORMATO].items = {L"H.264 · compatible", L"HEVC · pesa menos"};
    for (int i : {CURSOR, I_JUEGO, I_EQUIPO, I_MIC, REDUCIR, LLENAR}) C[i].valor = 1;
    for (int i : {V_JUEGO, V_EQUIPO, V_MIC}) C[i].valor = 100;
    mics = ListarMicrofonos();
    for (auto& m : mics) C[MIC].items.push_back(m.nombre);
    wchar_t v[MAX_PATH] = L"";
    SHGetFolderPathW(nullptr, CSIDL_MYVIDEO, nullptr, 0, v);
    carpeta = std::wstring(v) + L"\\Grabadora Ligera";
    juegos = {0};
    LlenarJuegos();
    Cargar();
    TextosAtajos();
    LimpiarTemporales();
    for (int i = 0; i < TOTAL; i++) { C[i].pos.Fijar((float)C[i].valor); C[i].cola.Fijar((float)C[i].valor); C[i].activa.Fijar(1); }
    C[I_MIC].activo = C[MIC].activo = !mics.empty();
    C[JUEGO].alAbrir = LlenarJuegos;
    C[JUEGO].alCambiar = ActualizarJuego;
    C[CARPETA].alCambiar = ElegirCarpeta;
    C[GRABA].alCambiar = Alternar;
    C[ABRIR].alCambiar = [] { CreateDirectoryW(carpeta.c_str(), nullptr); ShellExecuteW(hwnd, L"open", carpeta.c_str(), nullptr, nullptr, SW_SHOWNORMAL); };
}

// ---------- Dibujo ----------
const float FILA = 28;
int FilasVisibles(const Control& c) { return min((int)c.items.size(), 9); }
RectF RectMenu(int id) {
    const Control& c = C[id];
    float h = FilasVisibles(c) * FILA + 8, y = c.r.GetBottom() + 4;
    if (y + h > 678) y = c.r.Y - 4 - h;
    return RectF(c.r.X, y, c.r.Width, h);
}
const Color kBlanco(255, 255, 255, 255), kNegro(255, 0, 0, 0);

int Grupo(int id) { return id == LLENAR ? 1 : id == GRABA || id == ABRIR ? 4 : id >= REDUCIR ? 3 : id >= JUEGO ? 2 : 1; }

// Al abrir la ventana cada bloque aparece y sube, uno detrás de otro.
void EntrarGrupo(int g) {
    float t = gSinAnimaciones ? 1 : SalidaSuave((entrada - 0.07f * g) / 0.5f);
    L.alfa = t;
    L.moviendo = t < 1;
    L.Mover(0, (1 - t) * 18);
}

void DibujarControl(int id) {
    Control& c = C[id];
    RectF r = c.r;
    const Color fondo = (id == GRABA || id == ABRIR) ? kFondo : kTarjeta;
    const float hover = Limitar(c.hover.x), press = c.press.x, act = id == GRABA ? 0.78f + 0.22f * Limitar(c.activa.x) : Limitar(c.activa.x);
    auto at = [&](const Color& col) { return Mezcla(Mezcla(col, fondo, 0.55f), col, act); };
    switch (c.tipo) {
    case BOTON: {
        RectF q = r.Crecer(-press * 1.6f);
        L.Relleno(at(Mezcla(kCampo, kCampoH, hover)), q, 9);
        L.Borde(Alfa(kAcento2, hover * 0.35f), q.Crecer(-0.5f), 8.5f, 1);
        L.Escribir(c.texto, 12 - press * 0.25f, at(kTexto), r, 1);
        break;
    }
    case GRABAR: {
        const float m = Limitar(modo.x), esp = Limitar(espera.x);
        RectF q = r.Crecer(-press * 2.5f);
        Color a = Mezcla(kAcento, kRojo, m), b = Mezcla(kAcento2, kRojo2, m);
        float aire = grabando ? (std::sin(reloj * 2.6f) + 1) / 2 : 0;
        L.Resplandor(Mezcla(a, b, 0.5f), q, 14, 13, (0.16f + hover * 0.22f + aire * 0.16f) * act);
        a = at(Mezcla(a, kBlanco, hover * 0.10f)); b = at(Mezcla(b, kBlanco, hover * 0.10f));
        L.Degradado(a, b, q, 14);
        L.Borde(Alfa(kBlanco, 0.10f + hover * 0.10f), q.Crecer(-0.5f), 13.5f, 1);
        if (onda < 1) {
            float t = SalidaSuave(onda), lejos = max(origenOnda.X - r.X, r.GetRight() - origenOnda.X) + 20;
            L.Onda(Alfa(kBlanco, 0.24f * (1 - onda)), q, 14, origenOnda, 10 + t * lejos);
        }
        // Icono: el círculo se convierte en cuadrado; al esperar, en un indicador que gira.
        float x = r.X + (r.Width - 22 - anchoBoton.x) / 2 + 7, y = r.Y + r.Height / 2;
        if (m > 0.01f && esp < 0.99f) {
            for (int k = 0; k < 2; k++) {
                float f = std::fmod(reloj * 0.65f + k * 0.5f, 1.0f);
                L.Aro(Alfa(kBlanco, 0.45f * (1 - f) * (1 - f) * m * (1 - esp)), x, y, 8 + f * 11, 1.6f);
            }
        }
        float lado = 7 - m * 1.2f;
        L.Relleno(Alfa(kBlanco, 1 - esp), RectF(x - lado, y - lado, lado * 2, lado * 2), 7 - m * 4);
        if (esp > 0.01f) {
            float largo = 2.6f + 1.3f * std::sin(reloj * 3.1f);
            L.Aro(Alfa(kBlanco, 0.22f * esp), x, y, 7, 2);
            L.Arco(Alfa(kBlanco, esp), x, y, 7, reloj * 6.5f - largo / 2, largo, 2);
        }
        float t = SalidaSuave(txtBoton.t);
        RectF tr(x + 15, r.Y, 420, r.Height);
        if (txtBoton.t < 1) {
            bool antes = L.moviendo; L.moviendo = true;
            L.AbrirRecorte(q);
            L.Escribir(txtBoton.anterior, 16, Alfa(kBlanco, 1 - t * 1.6f), RectF(tr.X, tr.Y - t * 16, tr.Width, tr.Height), 0, true);
            L.Escribir(txtBoton.actual, 16, Alfa(kBlanco, t), RectF(tr.X, tr.Y + (1 - t) * 16, tr.Width, tr.Height), 0, true);
            L.CerrarRecorte();
            L.moviendo = antes;
        } else L.Escribir(txtBoton.actual, 16, kBlanco, tr, 0, true);
        break;
    }
    case INTERRUPTOR: {
        const float w = 38, h = 22, y = r.Y + (r.Height - h) / 2, p = c.pos.x;
        L.Relleno(at(Mezcla(Mezcla(kCampo, kCampoH, hover), kAcento, p)), RectF(r.X, y, w, h), h / 2);
        // La bolita se estira con la velocidad y al mantenerla pulsada.
        float d = 16, e = Limitar(press * 4 + std::fabs(c.pos.v) * 0.45f, 0, 7);
        float x = r.X + 3 + (w - d - 6 - e) * Limitar(p, -0.06f, 1.06f);
        L.Circulo(Alfa(kNegro, 0.18f * act), x + (d + e) / 2, y + 12.2f, 8.2f);
        L.Relleno(at(kBlanco), RectF(x, y + 3, d + e, d), d / 2);
        L.Escribir(c.texto, 12.5f, at(kTexto), RectF(r.X + w + 10, r.Y, r.Width - w - 10, r.Height));
        break;
    }
    case SEGMENTOS: {
        L.Relleno(at(Mezcla(kCampo, kCampoH, hover * 0.45f)), r, 9);
        // La pastilla sale rápido por delante y recoge la cola después.
        float w = r.Width / c.items.size(), m = 3 + press * 0.8f;
        float a = min(c.pos.x, c.cola.x), b = max(c.pos.x, c.cola.x);
        float izq = max(r.X + a * w + m, r.X + 2), der = min(r.X + (b + 1) * w - m, r.GetRight() - 2);
        RectF p(izq, r.Y + m, der - izq, r.Height - 2 * m);
        L.Resplandor(kAcento, p, 7, 5, 0.18f * act);
        L.Relleno(at(kAcento), p, 7);
        for (size_t i = 0; i < c.items.size(); i++)
            L.Escribir(c.items[i], 12, at(Mezcla(kGris, kBlanco, 1 - std::fabs(c.pos.x - i))), RectF(r.X + i * w, r.Y, w, r.Height), 1);
        break;
    }
    case LISTA: {
        const float g = Limitar(c.giro.x);
        L.Relleno(at(Mezcla(kCampo, kCampoH, max(hover, g))), r.Crecer(-press * 0.8f), 9);
        L.Borde(Alfa(kAcento2, max(hover * 0.35f, g * 0.9f)), r.Crecer(-0.5f), 8.5f, 1);
        std::wstring t = c.valor < (int)c.items.size() ? c.items[c.valor] : L"Ninguno";
        L.Escribir(t, 12, at(kTexto), RectF(r.X + 11, r.Y, r.Width - 40, r.Height));
        float cx = r.GetRight() - 17, cy = r.Y + r.Height / 2, k = 1 - 2 * c.giro.x;   // la flecha se da la vuelta
        L.Linea(at(kGris), cx - 4, cy - 2 * k, cx, cy + 2 * k, 1.6f);
        L.Linea(at(kGris), cx, cy + 2 * k, cx + 4, cy - 2 * k, 1.6f);
        break;
    }
    case TECLA: {
        bool pide = capturando == id - T_INICIO;
        L.Relleno(at(Mezcla(kCampo, kCampoH, hover)), r.Crecer(-press * 0.8f), 9);
        float g = Limitar(c.giro.x), aire = (std::sin(reloj * 5) + 1) / 2;
        L.Resplandor(kAcento2, r, 9, 7, g * (0.12f + 0.22f * aire));
        L.Borde(Alfa(kAcento2, max(hover * 0.35f, g * (0.65f + 0.35f * aire))), r.Crecer(-0.5f), 8.5f, 1 + g * 0.5f);
        L.Escribir(pide ? L"Pulsa una tecla..." : c.texto, 12, at(Mezcla(kTexto, kAcento2, g)), RectF(r.X + 4, r.Y, r.Width - 8, r.Height), 1, !pide);
        break;
    }
    case DESLIZADOR: {
        float pad = 8, y = r.Y + r.Height / 2, w = r.Width - 2 * pad, x = r.X + pad + w * Limitar(c.pos.x / 200);
        L.Relleno(at(kCampo), RectF(r.X + pad, y - 2, w, 4), 2);
        L.Relleno(at(kAcento), RectF(r.X + pad, y - 2, x - r.X - pad, 4), 2);
        L.Circulo(Alfa(kAcento, (hover * 0.20f + press * 0.14f) * act), x, y, 7 + hover * 4 + press * 3);
        L.Circulo(at(kBlanco), x, y, 5.5f + hover * 1.2f + press * 0.8f);
        break;
    }
    }
}

void DibujarMenu() {
    if (menu < 0 || C[menu].items.empty()) return;
    Control& c = C[menu];
    const float a = Limitar(menuA.x);
    RectF m = RectMenu(menu);
    bool arriba = m.Y < c.r.Y;
    L.alfa = a; L.moviendo = a < 1;
    L.Mover(0, (arriba ? 1 : -1) * (1 - a) * 6, 0.96f + 0.04f * a, PointF(m.X + m.Width / 2, arriba ? m.GetBottom() : m.Y));
    L.Resplandor(kNegro, RectF(m.X, m.Y + 5, m.Width, m.Height), 10, 16, 0.55f);
    L.Relleno(Color(255, 32, 35, 45), m, 10);
    L.Borde(Color(255, 64, 68, 88), m.Crecer(-0.5f), 9.5f, 1);
    L.AbrirRecorte(m);
    if (c.valor >= desplaz) L.Relleno(Color(255, 50, 54, 71), RectF(m.X + 4, m.Y + 4 + (c.valor - desplaz) * FILA, m.Width - 8, FILA), 7);
    L.Relleno(Alfa(kAcento, filaA.x), RectF(m.X + 4, m.Y + 4 + filaPos.x * FILA, m.Width - 8, FILA), 7);
    for (int k = 0; k < FilasVisibles(c); k++)
        L.Escribir(c.items[k + desplaz], 12, kTexto, RectF(m.X + 12, m.Y + 4 + k * FILA, m.Width - 24, FILA));
    L.CerrarRecorte();
}

void Dibujar() {
    txtEstado.Poner(estado);
    if (txtBoton.actual != C[GRABA].texto) {
        bool primera = txtBoton.actual.empty();
        txtBoton.Poner(C[GRABA].texto);
        anchoBoton.meta = L.Ancho(C[GRABA].texto, 16, true);
        if (primera) anchoBoton.Fijar(anchoBoton.meta);
        animando = true;
    }
    if (txtEstado.t < 1) animando = true;
    if (!L.Empezar(kFondo, S)) return;
    auto rot = [&](const wchar_t* s, float px, const Color& c, float x, float y, float w, float h, bool b = false) { L.Escribir(s, px, c, RectF(x, y, w, h), 0, b); };
    auto controles = [&](int g) { for (int i = 0; i < TOTAL; i++) if (Grupo(i) == g) DibujarControl(i); };

    EntrarGrupo(0);
    rot(L"Grabadora Ligera", 22, kTexto, 20, 14, 400, 34, true);
    rot(L"Pantalla, juego y voz en un solo clic", 12, kGris, 21, 48, 400, 20);

    EntrarGrupo(1);
    L.Relleno(kTarjeta, RectF(20, 78, 360, 392), 16);
    rot(L"VIDEO", 11, kAcento2, 36, 90, 200, 20, true);
    rot(L"Pantalla", 11, kGris, 36, 114, 200, 18);
    rot(L"Fluidez", 11, kGris, 36, 176, 200, 18);
    rot(L"Calidad", 11, kGris, 36, 238, 200, 18);
    rot(L"Formato MP4", 11, kGris, 36, 300, 200, 18);
    rot(L"Guardar en", 11, kGris, 36, 406, 200, 18);
    rot(carpeta.c_str(), 12, kTexto, 36, 426, 240, 28);
    controles(1);

    EntrarGrupo(2);
    L.Relleno(kTarjeta, RectF(400, 78, 360, 392), 16);
    rot(L"SONIDO", 11, kAcento2, 416, 90, 200, 20, true);
    rot(L"Juego abierto", 11, kGris, 416, 114, 200, 18);
    const int vol[] = {V_JUEGO, V_EQUIPO, V_MIC};
    for (int i = 0; i < 3; i++) {
        float y = 176 + 64.0f * i, n = Limitar(nivel[i]);
        L.Escribir(std::to_wstring(C[vol[i]].valor) + L"%", 11, kGris, RectF(680, y + 3, 63, 20), 2);
        L.Relleno(kCampo, RectF(417, y + 52, 326, 4), 2);
        if (n > 0.004f) L.Relleno(Mezcla(kVerde, kRojo, (n - 0.85f) / 0.12f), RectF(417, y + 52, max(4.0f, 326 * n), 4), 2);
    }
    controles(2);

    EntrarGrupo(3);
    L.Relleno(kTarjeta, RectF(20, 482, 740, 94), 16);
    rot(L"ATAJOS", 11, kAcento2, 36, 488, 200, 18, true);
    rot(L"Iniciar grabación", 11, kGris, 36, 508, 160, 18);
    rot(L"Detener grabación", 11, kGris, 208, 508, 160, 18);
    rot(L"TAMAÑO", 11, kAcento2, 416, 488, 200, 18, true);
    rot(L"Solo reemplaza el video si se ve igual que el original.", 11, kGris, 416, 540, 334, 18);
    controles(3);

    EntrarGrupo(4);
    controles(4);
    const float grupo = L.alfa, ba = Limitar(barraA.x);
    const float sube = ba * 5;   // el texto deja sitio a la barra de progreso
    if (ba > 0.01f) {
        L.alfa = grupo * ba;
        L.Relleno(kCampo, RectF(22, 646, 590, 4), 2);
        float w = max(4.0f, 590 * Limitar(barra.x));
        L.Relleno(kAcento, RectF(22, 646, w, 4), 2);
        float f = std::fmod(reloj * 0.55f, 1.0f), bx = 22 + (w + 90) * f - 90;   // brillo que recorre la barra
        float ini = max(22.0f, bx), fin = min(22 + w, bx + 90);
        if (!gSinAnimaciones && fin > ini) L.Relleno(Alfa(kBlanco, 0.30f * std::sin(f * 3.1416f)), RectF(ini, 646, fin - ini, 4), 2);
        L.alfa = grupo;
    }
    float t = SalidaSuave(txtEstado.t);
    RectF er(22, 644 + sube, 590, 36);
    if (txtEstado.t < 1) {
        L.moviendo = true;
        L.Escribir(txtEstado.anterior, 12, Alfa(kGris, 1 - t * 1.8f), RectF(er.X, er.Y - t * 8, er.Width, er.Height), 0, false, true);
        L.Escribir(txtEstado.actual, 12, Alfa(kGris, t), RectF(er.X, er.Y + (1 - t) * 8, er.Width, er.Height), 0, false, true);
    } else L.Escribir(txtEstado.actual, 12, kGris, er, 0, false, true);

    DibujarMenu();
    L.Terminar();
}

// ---------- Entrada ----------
bool Dentro(const RectF& r, PointF p) { return p.X >= r.X && p.X < r.GetRight() && p.Y >= r.Y && p.Y < r.GetBottom(); }
PointF Punto(LPARAM l) { return PointF(GET_X_LPARAM(l) / S, GET_Y_LPARAM(l) / S); }
int Bajo(PointF p) {
    for (int i = 0; i < TOTAL; i++) if (C[i].activo && Dentro(C[i].r, p)) return i;
    return -1;
}
int FilaBajo(PointF p) {
    if (abierto < 0) return -1;
    RectF m = RectMenu(abierto);
    if (!Dentro(m, p) || p.Y < m.Y + 4) return -1;
    int k = (int)((p.Y - m.Y - 4) / FILA);
    return k < FilasVisibles(C[abierto]) ? k + desplaz : -1;
}
void Arrastrar(int id, PointF p) {
    Control& c = C[id];
    int v = (int)std::lround((p.X - c.r.X - 8) / (c.r.Width - 16) * 200 / 5) * 5;
    c.valor = max(0, min(200, v));
    if (grabando && sesion)
        for (auto& t : sesion->pistas) if (ControlDe(*t) == id) t->volumen = c.valor;
}

// Avanza todas las animaciones "dt" segundos. Devuelve false cuando ya no se mueve nada.
bool Paso(float dt) {
    bool sigue = false;
    auto ir = [&](Resorte& r, float meta) { r.meta = meta; if (r.Paso(dt)) sigue = true; };
    for (int i = 0; i < TOTAL; i++) {
        Control& c = C[i];
        ir(c.hover, i == sobre || i == pulsado ? 1.0f : 0.0f);
        ir(c.press, i == pulsado ? 1.0f : 0.0f);
        ir(c.activa, c.activo ? 1.0f : 0.0f);
        ir(c.giro, i == abierto || (capturando >= 0 && i == T_INICIO + capturando) ? 1.0f : 0.0f);
        if (c.tipo == DESLIZADOR) { c.pos.w = 55; c.pos.z = 1; }
        ir(c.pos, (float)c.valor);
        ir(c.cola, (float)c.valor);
    }
    if (filaSobre >= 0) {
        if (filaA.x < 0.02f) filaPos.Fijar((float)(filaSobre - desplaz));
        filaPos.meta = (float)(filaSobre - desplaz);
    }
    if (filaPos.Paso(dt)) sigue = true;
    ir(filaA, filaSobre >= 0 ? 1.0f : 0.0f);
    ir(menuA, abierto >= 0 ? 1.0f : 0.0f);
    if (abierto < 0 && menuA.x < 0.01f) menu = -1;
    ir(modo, grabando ? 1.0f : 0.0f);
    ir(espera, ocupado ? 1.0f : 0.0f);
    int pc = compresor.porcentaje;
    bool reduce = pc >= 0 && !sesion;
    if (reduce) { if (barraA.x < 0.02f) barra.Fijar(0); barra.meta = pc / 100.0f; }
    if (barra.Paso(dt)) sigue = true;
    ir(barraA, reduce ? 1.0f : 0.0f);
    if (anchoBoton.Paso(dt)) sigue = true;
    if (txtEstado.Paso(dt)) sigue = true;
    if (txtBoton.Paso(dt)) sigue = true;
    // Medidores: suben al instante y caen despacio, como en una consola de audio.
    for (int i = 0; i < 3; i++) {
        float tau = nivelMeta[i] > nivel[i] ? 0.03f : 0.18f;
        nivel[i] += (nivelMeta[i] - nivel[i]) * (1 - std::exp(-dt / tau));
        if (std::fabs(nivel[i] - nivelMeta[i]) > 0.003f) sigue = true; else nivel[i] = nivelMeta[i];
    }
    if (onda < 1) { onda = gSinAnimaciones ? 1 : min(1.0f, onda + dt / 0.65f); sigue = true; }
    if (entrada < 1) { entrada = min(1.0f, entrada + dt); sigue = true; }
    // Movimientos continuos: latido, indicador de espera, barra y tecla en espera.
    if (!gSinAnimaciones) { reloj += dt; if (grabando || ocupado || reduce || capturando >= 0) sigue = true; }
    return sigue;
}

bool EnFoco() { return GetForegroundWindow() == hwnd; }
// Mientras juegas o trabajas en otra ventana se dibuja solo 10 veces por segundo, para no gastar recursos.
bool ModoAhorro() { return !EnFoco() && (grabando || ocupado || compresor.porcentaje >= 0); }

float TiempoDesdeUltimo(float tope) {
    long long a = Ticks();
    float dt = ultimoCuadro ? (float)((double)(a - ultimoCuadro) / TicksPerSecond()) : 1 / 120.0f;
    ultimoCuadro = a;
    return min(dt, tope);
}

// Un cuadro sincronizado con el monitor.
void Cuadro() {
    animando = Paso(TiempoDesdeUltimo(1 / 25.0f));
    Dibujar();
    ValidateRect(hwnd, nullptr);
    // Si el monitor no marca el ritmo (ventana tapada), se evita girar en vacío.
    double ms = (double)(Ticks() - ultimoCuadro) * 1000 / TicksPerSecond();
    if (ms < 3) Sleep(6);
}

// Datos en vivo mientras se graba: niveles y tiempo.
void Vigilar() {
    if (!sesion && !compresor.Ocupado()) { KillTimer(hwnd, 2); Animar(); return; }
    if (IsIconic(hwnd)) return;
    if (grabando && sesion) {
        for (float& n : nivelMeta) n = 0;
        for (auto& p : sesion->pistas) {
            int i = ControlDe(*p) == V_JUEGO ? 0 : ControlDe(*p) == V_EQUIPO ? 1 : 2;
            nivelMeta[i] = max(nivelMeta[i], min(1.0f, std::sqrt((float)p->nivel) * p->volumen / 100.0f));
        }
        if (!ocupado) {
            unsigned s = (unsigned)((GetTickCount64() - inicioGrab) / 1000);
            wchar_t t[64];
            wsprintfW(t, L"%02u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
            estado = std::wstring(L"Grabando ") + t + L" con " + sesion->codificador + L". " + sesion->avisos;
            int fw = sesion->fuenteW, fh = sesion->fuenteH;
            if (fw != sesion->ancho || fh != sesion->alto)
                estado += L"Pantalla a " + std::to_wstring(fw) + L" x " + std::to_wstring(fh) + L", video a " + std::to_wstring(sesion->ancho) + L" x " + std::to_wstring(sesion->alto) + L". ";
            if (s > 5 && sesion->total > 0 && sesion->perdidos * 20 > sesion->total) estado += L"Tu PC no da abasto: usa calidad Ligera o menos FPS.";
            static unsigned visto = ~0u;
            if (s != visto) { visto = s; SetWindowTextW(hwnd, (std::wstring(L"● ") + t + L" - Grabadora Ligera").c_str()); }
        }
    }
    if (ModoAhorro() || modal) {
        static int salto = 0;
        if (modal || ++salto % 2 == 0) { Paso(TiempoDesdeUltimo(0.15f)); Pintar(); }
    } else Animar();
}

void LeerPreferencia() {
    BOOL si = TRUE;
    if (SystemParametersInfoW(0x1042 /* SPI_GETCLIENTAREAANIMATION */, 0, &si, 0)) gSinAnimaciones = !si;
}

LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; BeginPaint(w, &ps);
        EndPaint(w, &ps);
        if (!IsIconic(w)) Dibujar();
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_TIMER: Vigilar(); return 0;
    case WM_ENTERSIZEMOVE: modal = true; return 0;
    case WM_EXITSIZEMOVE: modal = false; Animar(); return 0;
    case WM_ACTIVATE: case WM_SIZE: Animar(); break;
    case WM_SETTINGCHANGE: LeerPreferencia(); break;
    case WM_MOUSEMOVE: {
        PointF p = Punto(lp);
        TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, w, 0}; TrackMouseEvent(&t);
        if (pulsado >= 0 && C[pulsado].tipo == DESLIZADOR) Arrastrar(pulsado, p);
        filaSobre = FilaBajo(p);
        sobre = abierto >= 0 ? -1 : Bajo(p);
        SetCursor(LoadCursorW(nullptr, (sobre >= 0 || filaSobre >= 0) ? (LPCWSTR)IDC_HAND : (LPCWSTR)IDC_ARROW));
        Animar();
        return 0;
    }
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) return TRUE; break;
    case WM_MOUSELEAVE: sobre = filaSobre = -1; Animar(); return 0;
    case WM_LBUTTONDOWN: {
        PointF p = Punto(lp);
        if (abierto >= 0) {
            int f = FilaBajo(p), id = abierto;
            abierto = -1;
            if (f >= 0) { C[id].valor = f; if (C[id].alCambiar) C[id].alCambiar(); }
            filaSobre = -1; Animar();
            return 0;
        }
        pulsado = Bajo(p);
        CancelarCaptura();
        if (pulsado < 0) return 0;
        SetCapture(w);
        Control& c = C[pulsado];
        if (c.tipo == DESLIZADOR) Arrastrar(pulsado, p);
        if (c.tipo == SEGMENTOS) c.valor = max(0, min((int)c.items.size() - 1, (int)((p.X - c.r.X) / (c.r.Width / c.items.size()))));
        if (c.tipo == GRABAR) { origenOnda = p; onda = 0; }
        Animar();
        return 0;
    }
    case WM_LBUTTONUP: {
        int id = pulsado; pulsado = -1;
        ReleaseCapture();
        Animar();
        if (id < 0 || !C[id].activo || !Dentro(C[id].r, Punto(lp))) return 0;
        Control& c = C[id];
        if (c.tipo == INTERRUPTOR) c.valor = !c.valor;
        if (c.tipo == TECLA) {
            SoltarAtajos();   // para poder leer también las teclas que ya son atajo
            capturando = id - T_INICIO;
            SetFocus(w);
            estado = L"Pulsa la tecla o combinación que quieras (Esc cancela). Puede ser la misma para iniciar y detener.";
        }
        if (c.tipo == LISTA) {
            if (c.alAbrir) c.alAbrir();
            abierto = menu = id; sobre = -1;
            desplaz = max(0, min(c.valor, (int)c.items.size() - FilasVisibles(c)));
        } else if ((c.tipo == BOTON || c.tipo == GRABAR) && c.alCambiar) c.alCambiar();
        Animar();
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (abierto >= 0) {
            desplaz = max(0, min((int)C[abierto].items.size() - FilasVisibles(C[abierto]), desplaz - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA));
            Pintar();
        }
        return 0;
    case WM_SYSKEYDOWN:
        if (capturando >= 0) { TeclaCapturada((int)wp); return 0; }
        break;
    case WM_SYSCHAR: return 0;
    case WM_KEYUP:   // Windows solo avisa de Impr Pant al soltarla
        if (capturando >= 0 && wp == VK_SNAPSHOT) TeclaCapturada((int)wp);
        return 0;
    case WM_KILLFOCUS: CancelarCaptura(); return 0;
    case WM_KEYDOWN:
        if (capturando >= 0) { TeclaCapturada((int)wp); return 0; }
        if (wp == VK_ESCAPE && abierto >= 0) { abierto = -1; Animar(); } return 0;
    case WM_HOTKEY:
        if (atajo[0] == atajo[1] || (wp == 1 && !grabando) || (wp == 2 && grabando)) Alternar();
        return 0;
    case WM_GRAB_INICIADA:
        grabando = true; ocupado = false; C[GRABA].activo = true;
        TextosAtajos();
        if (sesion) for (auto& p : sesion->pistas) p->volumen = C[ControlDe(*p)].valor;
        inicioGrab = GetTickCount64();
        Animar();
        return 0;
    case WM_GRAB_TERMINADA:
        if (sesion) {
            sesion->Esperar(); estado = sesion->mensaje;
            if (sesion->guardado && C[REDUCIR].valor && !cerrarAlTerminar)
                compresor.Agregar({sesion->archivo, sesion->ancho, sesion->alto, sesion->aj.fps, sesion->aj.hevc});
            sesion.reset();
        }
        compresor.pausa = false;
        grabando = false; ocupado = false; C[GRABA].activo = true;
        TextosAtajos();
        Bloquear(false);
        nivelMeta[0] = nivelMeta[1] = nivelMeta[2] = 0;
        SetWindowTextW(w, L"Grabadora Ligera");
        Animar();
        if (cerrarAlTerminar) DestroyWindow(w);
        return 0;
    case WM_COMP_ESTADO:
        if (sesion) return 0;   // mientras se graba, manda el estado de la grabación
        if (wp == 1) { std::wstring r = compresor.Resultado(); if (!r.empty()) estado = r; }
        else if (compresor.porcentaje >= 0) estado = L"Reduciendo el tamaño sin perder calidad... " + std::to_wstring((int)compresor.porcentaje) + L"%. El video ya está guardado.";
        if (ModoAhorro() || modal) { Paso(TiempoDesdeUltimo(0.15f)); Pintar(); } else Animar();
        return 0;
    case WM_CLOSE:
        if (!sesion && compresor.Ocupado() &&
            MessageBoxW(w, L"Todavía se está reduciendo el tamaño de un video.\n\nSi cierras ahora, el video queda completo con su tamaño original. ¿Cerrar?", L"Grabadora Ligera", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        if (sesion) {  // primero se guarda el video y luego se cierra
            cerrarAlTerminar = true; sesion->parar = true; ocupado = true; estado = L"Guardando el video..."; Pintar();
            return 0;
        }
        Guardar();
        DestroyWindow(w);
        return 0;
    case WM_QUERYENDSESSION:
        if (sesion) { sesion->parar = true; sesion->Esperar(); }
        return TRUE;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int mostrar) {
    HANDLE unico = CreateMutexW(nullptr, TRUE, L"GrabadoraLigeraCpp");
    if (GetLastError() == ERROR_ALREADY_EXISTS) { MessageBoxW(nullptr, L"La grabadora ya está abierta.", L"Grabadora Ligera", MB_OK); return 0; }
    typedef BOOL(WINAPI * Dpi)(HANDLE);
    Dpi dpi = (Dpi)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (dpi) dpi((HANDLE)-4); else SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LeerPreferencia();

    WNDCLASSW wc = {};
    wc.lpfnWndProc = Proc; wc.hInstance = inst; wc.lpszClassName = L"GrabadoraLigera";
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));   // recursos/app.rc
    RegisterClassW(&wc);

    HDC dc = GetDC(nullptr); S = GetDeviceCaps(dc, LOGPIXELSX) / 96.0f; ReleaseDC(nullptr, dc);
    RECT area; SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    S = min(S, (area.bottom - area.top - 40) / 684.0f);  // que quepa en pantallas pequeñas
    DWORD estilo = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = {0, 0, (LONG)(780 * S), (LONG)(684 * S)};
    AdjustWindowRect(&r, estilo, FALSE);
    int an = r.right - r.left, al = r.bottom - r.top;
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"Grabadora Ligera", estilo,
                           area.left + (area.right - area.left - an) / 2, area.top + max(0L, (area.bottom - area.top - al) / 2), an, al, nullptr, nullptr, inst, nullptr);
    BOOL oscuro = TRUE; DwmSetWindowAttribute(hwnd, 20, &oscuro, sizeof(oscuro));
    if (!L.Iniciar(hwnd)) { MessageBoxW(nullptr, L"No se pudo iniciar Direct2D en este PC.", L"Grabadora Ligera", MB_OK | MB_ICONERROR); return 1; }
    Crear();
    if (int f = RegistrarAtajos()) estado = L"Otro programa usa " + NombreAtajo(atajo[f - 1]) + L". Cambia el atajo o graba con el botón.";
    compresor.Iniciar(hwnd);
    ShowWindow(hwnd, mostrar);

    Animar();
    MSG msg = {};
    while (msg.message != WM_QUIT) {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); continue; }
        if (animando && !IsIconic(hwnd) && !ModoAhorro()) Cuadro();
        else { WaitMessage(); ultimoCuadro = ModoAhorro() ? ultimoCuadro : 0; }   // en reposo no consume nada
    }
    if (!compresor.Cerrar()) TerminateProcess(GetCurrentProcess(), 0);   // Windows no respondió; el original está a salvo
    CoUninitialize();
    if (unico) CloseHandle(unico);
    return 0;
}
