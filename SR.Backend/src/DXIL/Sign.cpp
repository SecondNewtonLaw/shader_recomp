#include "SR/Backend/DXIL/Lower.hpp"

#include <cstring>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <unknwn.h>
#endif

// D3D12 checks the digest in the container header and refuses a container it did
// not see written: a zero digest is "unsigned", and any other value that does not
// match is "corrupt". The digest is written by dxil.dll, the validator the runtime
// itself ships with, when it approves a container - `dxc -Vd` leaves the field
// zero, which is how the difference was established.
//
// Signing is therefore not a compiler step: the library is loaded and its
// validator called in process, and nothing is spawned.

namespace SR::Backend::DXIL {
namespace {

#if defined(_WIN32)

// The slices of dxcapi.h this needs, so the backend does not take a dependency on
// the DXC headers. The vtable order is the one dxcapi.h declares.
struct IDxcBlob : IUnknown
{
    virtual void* STDMETHODCALLTYPE GetBufferPointer() = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetBufferSize() = 0;
};

struct IDxcOperationResult : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetStatus(HRESULT* status) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResult(IDxcBlob** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetErrorBuffer(IDxcBlob** errors) = 0;
};

struct IDxcValidator : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Validate(IDxcBlob* shader, UINT32 flags, IDxcOperationResult** result) = 0;
};

constexpr GUID kClsidValidator = {0x8ca3e215, 0xf728, 0x4cf3, {0x8c, 0xdd, 0x88, 0xaf, 0x91, 0x75, 0x87, 0xa1}};
constexpr GUID kIidValidator = {0xa6e82bd2, 0x1fd7, 0x4826, {0x98, 0x11, 0x28, 0x57, 0xe7, 0x97, 0xf4, 0x9a}};
constexpr GUID kIidBlob = {0x8ba5fb08, 0x5195, 0x40e2, {0xac, 0x58, 0x0d, 0x98, 0x9c, 0x3a, 0x01, 0x02}};

class Blob final : public IDxcBlob
{
public:
    explicit Blob(std::vector<std::uint8_t> bytes) : m_bytes(std::move(bytes)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (riid == IID_IUnknown || riid == kIidBlob)
        {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_refs)); }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG refs = InterlockedDecrement(&m_refs);
        if (refs == 0)
            delete this;
        return static_cast<ULONG>(refs);
    }

    void* STDMETHODCALLTYPE GetBufferPointer() override { return m_bytes.data(); }
    SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return m_bytes.size(); }

private:
    LONG m_refs = 1;
    std::vector<std::uint8_t> m_bytes;
};

std::string TextOf(IDxcBlob* blob)
{
    if (blob == nullptr || blob->GetBufferSize() == 0)
        return {};
    const auto* text = static_cast<const char*>(blob->GetBufferPointer());
    return std::string(text, blob->GetBufferSize());
}

Result<std::vector<std::uint8_t>> Sign(const std::vector<std::uint8_t>& container)
{
    // dxil.dll sits beside the application, which is where the runtime looks for
    // it too.
    HMODULE library = LoadLibraryA("dxil.dll");
    if (library == nullptr)
        return std::unexpected(Diagnostic::Error(
            "SR-DXIL-030",
            "dxil.dll is not available; D3D12 only loads a container it signed", 0));

    using CreateInstance = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
    const auto create =
        reinterpret_cast<CreateInstance>(reinterpret_cast<void*>(GetProcAddress(library, "DxcCreateInstance")));
    if (create == nullptr)
    {
        FreeLibrary(library);
        return std::unexpected(
            Diagnostic::Error("SR-DXIL-030", "dxil.dll does not export DxcCreateInstance", 0));
    }

    IDxcValidator* validator = nullptr;
    HRESULT hr = create(kClsidValidator, kIidValidator, reinterpret_cast<void**>(&validator));
    if (FAILED(hr) || validator == nullptr)
    {
        FreeLibrary(library);
        return std::unexpected(Diagnostic::Error("SR-DXIL-030", "dxil.dll has no validator", 0));
    }

    auto* blob = new Blob(container);
    IDxcOperationResult* result = nullptr;
    hr = validator->Validate(blob, 0, &result);

    Result<std::vector<std::uint8_t>> outcome = std::unexpected(
        Diagnostic::Error("SR-DXIL-030", "the validator did not run", 0));

    if (SUCCEEDED(hr) && result != nullptr)
    {
        HRESULT status = E_FAIL;
        result->GetStatus(&status);

        if (SUCCEEDED(status))
        {
            IDxcBlob* signedBlob = nullptr;
            if (SUCCEEDED(result->GetResult(&signedBlob)) && signedBlob != nullptr)
            {
                const auto* bytes = static_cast<const std::uint8_t*>(signedBlob->GetBufferPointer());
                outcome = std::vector<std::uint8_t>(bytes, bytes + signedBlob->GetBufferSize());
                signedBlob->Release();
            }
        }
        else
        {
            // The validator's own message names the construct it refused.
            IDxcBlob* errors = nullptr;
            std::string message = "the validator refused the container";
            if (SUCCEEDED(result->GetErrorBuffer(&errors)) && errors != nullptr)
            {
                const std::string text = TextOf(errors);
                if (!text.empty())
                    message = text;
                errors->Release();
            }
            outcome = std::unexpected(Diagnostic::Error("SR-DXIL-031", std::move(message), 0));
        }

        result->Release();
    }

    blob->Release();
    validator->Release();
    FreeLibrary(library);
    return outcome;
}

#endif

} // namespace

Result<std::vector<std::uint8_t>> SignContainer(const std::vector<std::uint8_t>& container)
{
#if defined(_WIN32)
    return Sign(container);
#else
    (void)container;
    return std::unexpected(
        Diagnostic::Error("SR-DXIL-030", "signing needs dxil.dll, which only ships on Windows", 0));
#endif
}

} // namespace SR::Backend::DXIL
