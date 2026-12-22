// Captura de audio con WASAPI: micrófono, todo el equipo, o solo un programa.
#pragma once
#include "comun.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propsys.h>
#include <cstdint>
#include <cmath>

enum class Fuente { Microfono, Equipo, SoloProceso, MenosProceso };

struct Mic { std::wstring id, nombre; };

static const int RATE = 48000;

static const GUID kClsidEnum = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID kIidEnum = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID kIidAudioClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID kIidCapture = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
static const GUID kIidHandler = {0x41D949AB, 0x9862, 0x444A, {0x80, 0xF6, 0xC2, 0x61, 0x33, 0x4D, 0xA5, 0xEB}};
static const GUID kIidAgile = {0x94EA2B94, 0xE9CC, 0x49E0, {0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90}};
static const PROPERTYKEY kNombre = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};

inline std::vector<Mic> ListarMicrofonos() {
    std::vector<Mic> out;
    Com<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(kClsidEnum, nullptr, CLSCTX_ALL, kIidEnum, (void**)en.put()))) return out;
    Com<IMMDeviceCollection> col;
    UINT n = 0;
    if (FAILED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, col.put()))) return out;
    col->GetCount(&n);
    // El predeterminado va primero.
    std::wstring def;
    { Com<IMMDevice> d; LPWSTR id = nullptr; if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, d.put())) && SUCCEEDED(d->GetId(&id))) { def = id; CoTaskMemFree(id); } }
    for (UINT i = 0; i < n; i++) {
        Com<IMMDevice> d; Com<IPropertyStore> st; LPWSTR id = nullptr;
        if (FAILED(col->Item(i, d.put())) || FAILED(d->GetId(&id))) continue;
        Mic m; m.id = id; m.nombre = L"Micrófono " + std::to_wstring(i + 1); CoTaskMemFree(id);
        if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, st.put()))) {
            PROPVARIANT v; PropVariantInit(&v);
            if (SUCCEEDED(st->GetValue(kNombre, &v)) && v.vt == VT_LPWSTR) m.nombre = v.pwszVal;
            PropVariantClear(&v);
        }
        if (m.id == def) out.insert(out.begin(), m); else out.push_back(m);
    }
    return out;
}

// Aviso de Windows cuando termina de activar la captura de un programa.
struct Activador : IActivateAudioInterfaceCompletionHandler {
    std::atomic<LONG> refs{1};
    HANDLE listo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    virtual ~Activador() { CloseHandle(listo); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, kIidHandler) || IsEqualGUID(iid, kIidAgile)) { *out = this; AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { LONG r = --refs; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) override { SetEvent(listo); return S_OK; }
};

inline HRESULT ActivarProceso(DWORD pid, bool incluir, IAudioClient** out) {
    typedef HRESULT(WINAPI * Fn)(LPCWSTR, REFIID, PROPVARIANT*, IActivateAudioInterfaceCompletionHandler*, IActivateAudioInterfaceAsyncOperation**);
    Fn activar = (Fn)(void*)GetProcAddress(LoadLibraryW(L"Mmdevapi.dll"), "ActivateAudioInterfaceAsync");
    if (!activar) return E_NOTIMPL;
    struct { int tipo; DWORD pid; int modo; } params = {1, pid, incluir ? 0 : 1};
    PROPVARIANT prop; PropVariantInit(&prop);
    prop.vt = VT_BLOB; prop.blob.cbSize = sizeof(params); prop.blob.pBlobData = (BYTE*)&params;
    Activador* h = new Activador();
    Com<IActivateAudioInterfaceAsyncOperation> op;
    HRESULT hr = activar(L"VAD\\Process_Loopback", kIidAudioClient, &prop, h, op.put());
    if (SUCCEEDED(hr)) {
        if (WaitForSingleObject(h->listo, 3000) != WAIT_OBJECT_0) hr = E_FAIL;
        else {
            HRESULT res = E_FAIL; IUnknown* unk = nullptr;
            hr = op->GetActivateResult(&res, &unk);
            if (SUCCEEDED(hr)) hr = res;
            if (SUCCEEDED(hr)) hr = unk->QueryInterface(kIidAudioClient, (void**)out);
            if (unk) unk->Release();
        }
    }
    h->Release();
    return hr;
}

// Cada pista guarda sus muestras en un anillo, colocadas según el reloj común.
class Pista {
public:
    static const long long CAP = RATE * 4;
    Fuente tipo; DWORD pid = 0; std::wstring dispositivo, titulo;
    std::atomic<int> volumen{100};
    std::atomic<float> nivel{0};
    std::wstring error;

    // Empieza a capturar; no guarda nada hasta que Arrancar() fije el instante cero.
    bool Iniciar() {
        anillo.assign(CAP * 2, 0);
        listo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        hilo = std::thread([this] { Correr(); });
        WaitForSingleObject(listo, 5000);
        return error.empty();
    }
    void Reiniciar() { parar = false; }
    void Arrancar(long long t0) { inicio = t0; }
    void Detener() {
        parar = true;
        if (hilo.joinable()) hilo.join();
        if (listo) { CloseHandle(listo); listo = nullptr; }
    }
    ~Pista() { Detener(); }

    // Entrega (y borra) las muestras [desde, desde+n).
    void Leer(long long desde, int n, int16_t* out) {
        std::lock_guard<std::mutex> g(candado);
        for (int i = 0; i < n; i++) {
            long long k = ((desde + i) % CAP) * 2;
            out[i * 2] = anillo[k]; out[i * 2 + 1] = anillo[k + 1];
            anillo[k] = anillo[k + 1] = 0;
        }
        leido = desde + n;
    }

private:
    std::vector<int16_t> anillo;
    std::mutex candado;
    std::thread hilo;
    std::atomic<bool> parar{false};
    HANDLE listo = nullptr;
    std::atomic<long long> inicio{0};
    long long leido = 0;

    void Poner(long long pos, const int16_t* datos, int n) {
        std::lock_guard<std::mutex> g(candado);
        for (int i = 0; i < n; i++) {
            long long p = pos + i;
            if (p < leido || p >= leido + CAP) continue;
            long long k = (p % CAP) * 2;
            anillo[k] = datos ? datos[i * 2] : 0;
            anillo[k + 1] = datos ? datos[i * 2 + 1] : 0;
        }
    }

    long long Transcurrido() { return (long long)((double)(Ticks() - inicio) * RATE / TicksPerSecond()); }

    HRESULT Abrir(IAudioClient** cli, HANDLE evento) {
        DWORD flags = 0x80000000u | 0x08000000u | AUDCLNT_STREAMFLAGS_EVENTCALLBACK;  // conversión automática
        HRESULT hr;
        if (tipo == Fuente::SoloProceso || tipo == Fuente::MenosProceso) {
            hr = ActivarProceso(pid, tipo == Fuente::SoloProceso, cli);
            flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        } else {
            Com<IMMDeviceEnumerator> en; Com<IMMDevice> dev;
            hr = CoCreateInstance(kClsidEnum, nullptr, CLSCTX_ALL, kIidEnum, (void**)en.put());
            if (FAILED(hr)) return hr;
            if (tipo == Fuente::Equipo) { hr = en->GetDefaultAudioEndpoint(eRender, eConsole, dev.put()); flags |= AUDCLNT_STREAMFLAGS_LOOPBACK; }
            else if (dispositivo.empty()) hr = en->GetDefaultAudioEndpoint(eCapture, eConsole, dev.put());
            else hr = en->GetDevice(dispositivo.c_str(), dev.put());
            if (FAILED(hr)) return hr;
            hr = dev->Activate(kIidAudioClient, CLSCTX_ALL, nullptr, (void**)cli);
        }
        if (FAILED(hr)) return hr;
        WAVEFORMATEX wf = {WAVE_FORMAT_PCM, 2, RATE, RATE * 4, 4, 16, 0};
        hr = (*cli)->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 2000000, 0, &wf, nullptr);
        if (FAILED(hr)) return hr;
        return (*cli)->SetEventHandle(evento);
    }

    void Correr() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        HANDLE evento = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        {
            Com<IAudioClient> cli; Com<IAudioCaptureClient> cap;
            HRESULT hr = Abrir(cli.put(), evento);
            if (SUCCEEDED(hr)) hr = cli->GetService(kIidCapture, (void**)cap.put());
            if (SUCCEEDED(hr)) hr = cli->Start();
            if (FAILED(hr)) { wchar_t b[32]; wsprintfW(b, L"error 0x%08X", (unsigned)hr); error = b; }
            SetEvent(listo);
            long long escrito = 0;
            while (SUCCEEDED(hr) && !parar) {
                WaitForSingleObject(evento, 50);
                UINT32 paquete = 0;
                hr = cap->GetNextPacketSize(&paquete);
                while (SUCCEEDED(hr) && paquete > 0) {
                    BYTE* datos; UINT32 n; DWORD f;
                    hr = cap->GetBuffer(&datos, &n, &f, nullptr, nullptr);
                    if (FAILED(hr)) break;
                    long long esperado = inicio ? Transcurrido() - n : 0;
                    // Tras un silencio (sin paquetes) o una deriva grande, se vuelve a alinear.
                    if (esperado - escrito > RATE / 10 || escrito - esperado > RATE / 2) escrito = std::max(0LL, esperado);
                    const int16_t* s = (f & AUDCLNT_BUFFERFLAGS_SILENT) ? nullptr : (const int16_t*)datos;
                    int pico = 0;
                    if (s) for (UINT32 i = 0; i < n * 2; i += 8) pico = std::max(pico, std::abs((int)s[i]));
                    nivel = pico / 32768.0f;
                    if (inicio) { Poner(escrito, s, (int)n); escrito += n; }
                    else escrito = 0;
                    cap->ReleaseBuffer(n);
                    hr = cap->GetNextPacketSize(&paquete);
                }
                if (inicio && Transcurrido() - escrito > RATE / 4) nivel = 0;
            }
            if (cli) cli->Stop();
        }
        CloseHandle(evento);
        CoUninitialize();
    }
};
