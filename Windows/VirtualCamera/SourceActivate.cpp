// The COM class Windows creates for the StageCam virtual camera. MFCreateVirtualCamera is given
// its CLSID; the Frame Server CoCreates it, then calls IMFActivate::ActivateObject to get the
// media source.

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <wrl.h>
#include <wrl/module.h>

#include <mutex>

#include "../Shared/StageCamShared.h"
#include "MediaSource.h"

using Microsoft::WRL::ComPtr;

class __declspec(uuid("36403D13-FE73-43F9-A49D-CD275555EDE8")) SourceActivate
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          Microsoft::WRL::ChainInterfaces<IMFActivate, IMFAttributes>,
                                          Microsoft::WRL::FtmBase> {
public:
    // CoCreatableClass constructs with Make<>, which never calls RuntimeClassInitialize.
    // MFCreateAttributes only fails when out of memory.
    SourceActivate() { MFCreateAttributes(&attributes_, 4); }

    // IMFActivate
    IFACEMETHODIMP ActivateObject(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        std::lock_guard guard(lock_);
        if (!source_) {
            HRESULT hr = Microsoft::WRL::MakeAndInitialize<MediaSource>(&source_, attributes_.Get());
            if (FAILED(hr)) return hr;
        }
        return source_->QueryInterface(riid, object);
    }

    IFACEMETHODIMP ShutdownObject() override {
        std::lock_guard guard(lock_);
        if (source_) {
            source_->Shutdown();
            source_.Reset();
        }
        return S_OK;
    }

    IFACEMETHODIMP DetachObject() override {
        std::lock_guard guard(lock_);
        source_.Reset();
        return S_OK;
    }

    // IMFAttributes: delegated to an inner attribute store.
    IFACEMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { return attributes_->GetItem(k, v); }
    IFACEMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return attributes_->GetItemType(k, t); }
    IFACEMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override { return attributes_->CompareItem(k, v, r); }
    IFACEMETHODIMP Compare(IMFAttributes* t, MF_ATTRIBUTES_MATCH_TYPE m, BOOL* r) override { return attributes_->Compare(t, m, r); }
    IFACEMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { return attributes_->GetUINT32(k, v); }
    IFACEMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { return attributes_->GetUINT64(k, v); }
    IFACEMETHODIMP GetDouble(REFGUID k, double* v) override { return attributes_->GetDouble(k, v); }
    IFACEMETHODIMP GetGUID(REFGUID k, GUID* v) override { return attributes_->GetGUID(k, v); }
    IFACEMETHODIMP GetStringLength(REFGUID k, UINT32* l) override { return attributes_->GetStringLength(k, l); }
    IFACEMETHODIMP GetString(REFGUID k, LPWSTR v, UINT32 s, UINT32* l) override { return attributes_->GetString(k, v, s, l); }
    IFACEMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* l) override { return attributes_->GetAllocatedString(k, v, l); }
    IFACEMETHODIMP GetBlobSize(REFGUID k, UINT32* s) override { return attributes_->GetBlobSize(k, s); }
    IFACEMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 s, UINT32* l) override { return attributes_->GetBlob(k, b, s, l); }
    IFACEMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* s) override { return attributes_->GetAllocatedBlob(k, b, s); }
    IFACEMETHODIMP GetUnknown(REFGUID k, REFIID r, LPVOID* p) override { return attributes_->GetUnknown(k, r, p); }
    IFACEMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return attributes_->SetItem(k, v); }
    IFACEMETHODIMP DeleteItem(REFGUID k) override { return attributes_->DeleteItem(k); }
    IFACEMETHODIMP DeleteAllItems() override { return attributes_->DeleteAllItems(); }
    IFACEMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return attributes_->SetUINT32(k, v); }
    IFACEMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return attributes_->SetUINT64(k, v); }
    IFACEMETHODIMP SetDouble(REFGUID k, double v) override { return attributes_->SetDouble(k, v); }
    IFACEMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return attributes_->SetGUID(k, v); }
    IFACEMETHODIMP SetString(REFGUID k, LPCWSTR v) override { return attributes_->SetString(k, v); }
    IFACEMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 s) override { return attributes_->SetBlob(k, b, s); }
    IFACEMETHODIMP SetUnknown(REFGUID k, IUnknown* u) override { return attributes_->SetUnknown(k, u); }
    IFACEMETHODIMP LockStore() override { return attributes_->LockStore(); }
    IFACEMETHODIMP UnlockStore() override { return attributes_->UnlockStore(); }
    IFACEMETHODIMP GetCount(UINT32* c) override { return attributes_->GetCount(c); }
    IFACEMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return attributes_->GetItemByIndex(i, k, v); }
    IFACEMETHODIMP CopyAllItems(IMFAttributes* d) override { return attributes_->CopyAllItems(d); }

private:
    std::mutex lock_;
    ComPtr<IMFAttributes> attributes_;
    ComPtr<MediaSource> source_;
};

CoCreatableClass(SourceActivate);
