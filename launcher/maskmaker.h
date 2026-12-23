// The mask maker: a page of the launcher (Customise Game > Mask maker) where players paint masks of
// their own. It starts from a mask they have (the disc's, their DLC, the PS3 one), shows it in
// 3D, and saves it as a mask pack of its own (CUSTOMMASK01 ..), beside the DLC masks: the game
// lists it on its mask screen, and the mask it was made from stays as it is.
//
// The same page paints Rick himself (Customise Game > Rick's look): his skin, jeans and shoes, saved in
// <hdd>\rick (rickfile.h), which the game puts on him when it starts.
//
// maskfile.h reads and writes the models, maskpaint.h paints and draws them. What is needed to
// go on with a mask later (its first colours and the paint) is kept in <hdd>\masks.
#pragma once

#include "blood_ui.h"
#include "maskpaint.h"
#include "pad.h"
#include "rickfile.h"

#include <commdlg.h>
#include <wincodec.h>

namespace sh::maskmaker
{
    namespace fs = std::filesystem;
    using ui::Data;
    using ui::K;
    using ui::Kind;

    // The controls' ids, clear of the launcher's own.
    enum : int { kBase = 700, kTint, kStrength, kBright, kTool, kPaint, kSize, kBoth, kPicture, kUndo, kBack, kAgain, kDelete, kSave, kView,
                 kNameEdit = 730, kNameNew };
    enum Tool { kBrush, kRub, kThrow };

    struct Base { std::wstring name; fs::path model; int number = 0; };   // number: of a mask made here
    struct State
    {
        HWND window = nullptr, view = nullptr;
        fs::path content, disc, masks;           // the DLC folder; the disc's files; where our own notes go
        std::function<void()> closed;
        std::vector<HWND> hidden, rows;
        std::vector<Base> bases;
        int base = 0;
        bool rick = false;                       // Rick's page, not the masks'
        int group = 0;                           // the part of Rick the colour rows are for
        fs::path hdd;                            // Rick's: where his paint goes
        mask::Model model;
        mask::Easel easel;
        bool loaded = false, dirty = false;
        mask::Colour colour{ 170, 8, 8 };
        mask::Picture picture;                   // to throw on
        // The view.
        mask::Picture drawn;
        int more = 1;                            // drawn this many times larger
        bool stale = true, painting = false, turning = false, inside = false;
        POINT last{};
        WPARAM padEnter = 0;
        std::wstring name;                       // of the mask being changed
    };
    inline State s;
    inline bool IsOpen() { return s.view != nullptr; }
    inline HWND Item(int id) { return GetDlgItem(s.window, id); }
    inline int Value(int id) { return Data(Item(id))->value; }
    inline void SetValue(int id, int v)
    {
        Data(Item(id))->value = v;
        InvalidateRect(Item(id), nullptr, FALSE);
    }
    inline int Say(const std::wstring& text, UINT type) { return MessageBoxW(s.window, text.c_str(), s.rick ? L"Rick's look" : L"Mask maker", type); }
    inline mask::Look& LookNow() { return s.easel.looks[size_t(s.group)]; }

    // ---- The masks there are ----
    inline std::wstring NameOf(const fs::path& pack)
    {
        const mask::Bytes b = mask::ReadFile(fs::path(pack.wstring() + L".name"));
        std::wstring name;
        for (size_t i = 0; i + 1 < b.size() && (b[i] || b[i + 1]); i += 2)
            name += wchar_t(b[i] | b[i + 1] << 8);
        return name.empty() ? pack.filename().wstring() : name;
    }
    inline int NumberOf(const fs::path& pack)   // of a mask made here, or 0
    {
        for (int i = 1; i < 100; i++)
            if (!_wcsicmp(pack.filename().c_str(), fs::path(mask::PackFolder(i)).c_str()))
                return i;
        return 0;
    }
    inline fs::path ModelIn(const fs::path& pack)   // <pack>\<its folder>\dlc_heads\xbox360\*.nif
    {
        std::error_code ec;
        for (fs::directory_iterator dir(pack, ec), end; !ec && dir != end; dir.increment(ec))
        {
            std::error_code none;
            for (fs::directory_iterator f(dir->path() / "dlc_heads" / "xbox360", none), last; !none && f != last; f.increment(none))
                if (!_wcsicmp(f->path().extension().c_str(), L".nif"))
                    return f->path();
        }
        return {};
    }
    inline void FindBases()
    {
        std::error_code ec;
        std::vector<Base> packs, mine;
        for (fs::directory_iterator it(s.content, ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code ignored;
            if (!it->is_directory(ignored))
                continue;
            const fs::path model = ModelIn(it->path());
            if (model.empty())
                continue;
            const int number = NumberOf(it->path());
            (number ? mine : packs).push_back({ (number ? L"Mine: " : L"") + NameOf(it->path()), model, number });
        }
        s.bases.clear();
        const fs::path own = s.disc / "data" / "dlc_heads" / "xbox360" / "dlc_xbox_mask.nif";
        if (!s.disc.empty() && fs::exists(own, ec))
            s.bases.push_back({ L"The Xbox 360 Mask (disc)", own, 0 });
        s.bases.insert(s.bases.end(), packs.begin(), packs.end());
        std::sort(mine.begin(), mine.end(), [](const Base& a, const Base& b) { return a.number < b.number; });
        s.bases.insert(s.bases.end(), mine.begin(), mine.end());
    }
    inline void ListBases()
    {
        auto& items = Data(Item(kBase))->items;
        items.clear();
        for (const Base& b : s.bases)
            items.push_back(b.name);
        SetValue(kBase, s.base);
    }

    // ---- Our own notes about a mask: "SHMASK1", the look, the first colours, the paint ----
    inline fs::path NotesOf(int number) { return s.masks / (mask::PackFolder(number) + ".mask"); }
    inline bool SaveNotes(int number)
    {
        const mask::Look& l = s.easel.looks[0];
        const mask::Picture& p = s.easel.sheets[0].base;
        mask::Bytes out{ 'S', 'H', 'M', 'A', 'S', 'K', '1', 0, l.tint.r, l.tint.g, l.tint.b, uint8_t(l.strength), uint8_t(l.brightness),
                         uint8_t(p.w / 16), uint8_t(p.h / 16), 0 };
        out.insert(out.end(), p.rgba.begin(), p.rgba.end());
        out.insert(out.end(), s.easel.sheets[0].paint.rgba.begin(), s.easel.sheets[0].paint.rgba.end());
        return mask::WriteFile(NotesOf(number), out.data(), out.size());
    }
    inline void LoadNotes(int number)
    {
        const mask::Bytes b = mask::ReadFile(NotesOf(number));
        const size_t n = s.easel.sheets[0].paint.rgba.size();
        if (b.size() != 16 + n * 2 || std::memcmp(b.data(), "SHMASK1", 8) || b[13] * 16 != s.easel.sheets[0].paint.w || b[14] * 16 != s.easel.sheets[0].paint.h)
            return;   // made elsewhere: go on from its colours as they are
        mask::Picture first(s.easel.sheets[0].paint.w, s.easel.sheets[0].paint.h);
        std::copy(b.begin() + 16, b.begin() + 16 + ptrdiff_t(n), first.rgba.begin());
        std::copy(b.begin() + 16 + ptrdiff_t(n), b.end(), s.easel.sheets[0].paint.rgba.begin());
        s.easel.looks[0].tint = { b[8], b[9], b[10] };
        s.easel.looks[0].strength = std::min<int>(b[11], 100), s.easel.looks[0].brightness = std::clamp<int>(b[12], 30, 200);
        s.easel.SetBase(std::move(first));
    }

    // ---- Keeping the page up to date ----
    inline void Redraw()
    {
        s.stale = true;
        InvalidateRect(s.view, nullptr, FALSE);
    }
    inline COLORREF Rgb(mask::Colour c) { return RGB(c.r, c.g, c.b); }
    inline void ShowState()
    {
        Data(Item(kTint))->swatch = long(Rgb(LookNow().tint));
        Data(Item(kPaint))->swatch = long(Rgb(s.colour));
        SetValue(kStrength, LookNow().strength);
        SetValue(kBright, LookNow().brightness);
        for (int id : { kTint, kPaint })
            InvalidateRect(Item(id), nullptr, FALSE);
        EnableWindow(Item(kUndo), s.easel.CanUndo());
        EnableWindow(Item(kSave), s.loaded);
        std::error_code ec;
        const bool saved = s.rick ? fs::exists(rick::PaintFile(s.hdd), ec) : s.loaded && s.bases[size_t(s.base)].number;
        ShowWindow(Item(kDelete), saved ? SW_SHOW : SW_HIDE);
    }
    inline void Changed()
    {
        s.dirty = true;
        s.easel.Refresh();
        ShowState();
        Redraw();
    }
    inline bool MayLeave()   // the mask on the page has changes that would go
    {
        return !s.dirty || Say(std::wstring(s.rick ? L"Rick" : L"This mask") + L" has changes you haven't saved.\n\nLeave without saving?", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
    }
    inline void LoadBase(int pick)
    {
        s.base = std::clamp(pick, 0, std::max(0, int(s.bases.size()) - 1));
        s.loaded = false, s.dirty = false;
        s.name.clear();
        s.easel.looks[0] = {};
        if (!s.bases.empty())
        {
            const Base& b = s.bases[size_t(s.base)];
            std::string why;
            SetCursor(LoadCursorW(nullptr, IDC_WAIT));
            mask::Model next;
            s.loaded = next.Load(mask::ReadFile(b.model), why);
            if (s.loaded)
                s.model = std::move(next), s.easel.Show(s.model);
            if (s.loaded && b.number)
            {
                LoadNotes(b.number);
                s.name = NameOf(s.content / mask::PackFolder(b.number));
            }
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            if (!s.loaded)
                Say(b.name + L" can't be used: " + std::wstring(why.begin(), why.end()) + L".", MB_ICONWARNING);
        }
        SetValue(kBase, s.base);
        ShowState();
        Redraw();
    }

    // ---- Choosing ----
    inline bool PickColour(int row, mask::Colour& c)
    {
        static const struct { const wchar_t* name; mask::Colour c; } kColours[] = {
            { L"Blood red", { 170, 8, 8 } }, { L"Bone", { 232, 220, 194 } }, { L"White", { 250, 250, 250 } }, { L"Grey", { 120, 120, 124 } },
            { L"Black", { 16, 14, 16 } }, { L"Gold", { 226, 168, 34 } }, { L"Orange", { 236, 104, 14 } }, { L"Toxic green", { 120, 226, 34 } },
            { L"Swamp green", { 52, 92, 40 } }, { L"Ice blue", { 130, 206, 240 } }, { L"Blue", { 34, 78, 214 } }, { L"Purple", { 112, 36, 168 } },
            { L"Pink", { 240, 92, 160 } },
        };
        std::vector<ui::MenuItem> items;
        int id = 1;
        for (auto& k : kColours)
            items.push_back({ id++, k.name, k.c.r == c.r && k.c.g == c.g && k.c.b == c.b });
        items.push_back({ 0, L"", false });
        items.push_back({ 100, L"Any colour...", false });
        const int pick = ui::PickFrom(s.window, items, ui::BelowValue(Item(row)), TPM_CENTERALIGN);
        if (pick >= 1 && pick < id)
        {
            c = kColours[pick - 1].c;
            return true;
        }
        if (pick != 100)
            return false;
        static COLORREF own[16] = {};
        CHOOSECOLORW cc{};
        cc.lStructSize = sizeof(cc);
        cc.hwndOwner = s.window;
        cc.rgbResult = Rgb(c);
        cc.lpCustColors = own;
        cc.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (!ChooseColorW(&cc))
            return false;
        c = { GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult) };
        return true;
    }
    // Any picture Windows can read, at most 1024 pixels a side.
    inline mask::Picture LoadPicture(const wchar_t* file)
    {
        mask::Picture out;
        IWICImagingFactory* wic = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICBitmapScaler* scaler = nullptr;
        IWICFormatConverter* rgba = nullptr;
        UINT w = 0, h = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(wic->CreateDecoderFromFilename(file, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w && h)
        {
            const double k = std::min(1.0, 1024.0 / std::max(w, h));
            const UINT tw = std::max(1u, UINT(w * k)), th = std::max(1u, UINT(h * k));
            if (SUCCEEDED(wic->CreateFormatConverter(&rgba)) &&
                SUCCEEDED(rgba->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
                SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(rgba, tw, th, WICBitmapInterpolationModeFant)))
            {
                mask::Picture p{ int(tw), int(th) };
                if (SUCCEEDED(scaler->CopyPixels(nullptr, tw * 4, UINT(p.rgba.size()), p.rgba.data())))
                    out = std::move(p);
            }
        }
        for (IUnknown* u : std::initializer_list<IUnknown*>{ scaler, rgba, frame, decoder, wic })
            if (u)
                u->Release();
        return out;
    }
    inline bool ChoosePicture()
    {
        wchar_t file[MAX_PATH] = {};
        OPENFILENAMEW ofn{ sizeof(ofn) };
        ofn.hwndOwner = s.window;
        ofn.lpstrFilter = L"Pictures (*.png, *.jpg, *.bmp, *.gif)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = L"A picture to put on (a PNG with a see-through background works best)";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&ofn))
            return false;
        mask::Picture p = LoadPicture(file);
        if (!p)
        {
            Say(L"That picture couldn't be opened.", MB_ICONWARNING);
            return false;
        }
        s.picture = std::move(p);
        SetValue(kTool, kThrow);
        Redraw();
        return true;
    }

    // ---- The name, in a small window ----
    struct Naming { HWND window = nullptr; int result = 0; bool done = false; std::wstring text; };
    inline Naming s_naming;
    inline LRESULT CALLBACK NameProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
    {
        switch (msg)
        {
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK || LOWORD(wp) == kNameNew)
            {
                std::wstring t = ui::TextOf(GetDlgItem(h, kNameEdit));
                t.erase(0, t.find_first_not_of(L" \t"));
                t.erase(t.find_last_not_of(L" \t") + 1);
                if (t.empty())
                    return 0;
                s_naming.text = t, s_naming.result = LOWORD(wp), s_naming.done = true;
            }
            else if (LOWORD(wp) == IDCANCEL)
                s_naming.done = true;
            return 0;
        case WM_CLOSE: s_naming.done = true; return 0;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT:
        {
            LRESULT r = 0;
            theme::CtlColor(msg, wp, lp, r);
            return r;
        }
        case WM_NOTIFY:
        {
            LRESULT r = 0;
            if (theme::Notify(lp, r))
                return r;
            break;
        }
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
    // IDOK, kNameNew (as another mask; offered when changing one) or 0. text: the name, in and out.
    inline int AskName(std::wstring& text, bool again)
    {
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        static bool registered = false;
        if (!registered)
        {
            WNDCLASSEXW wc{ sizeof(wc) };
            wc.lpfnWndProc = NameProc;
            wc.hInstance = instance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = theme::BgBrush();
            wc.lpszClassName = L"SplatterhouseMaskName";
            RegisterClassExW(&wc);
            registered = true;
        }
        const int w = K(760), h = K(230);
        RECT rc{ 0, 0, w, h }, owner;
        const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
        AdjustWindowRect(&rc, style, FALSE);
        GetWindowRect(s.window, &owner);
        const int ww = rc.right - rc.left, hh = rc.bottom - rc.top;
        s_naming = {};
        s_naming.window = CreateWindowExW(0, L"SplatterhouseMaskName", L"Name your mask", style, (owner.left + owner.right - ww) / 2,
                                          (owner.top + owner.bottom - hh) / 2, ww, hh, s.window, nullptr, instance, nullptr);
        theme::DarkTitleBar(s_naming.window);
        HFONT font = CreateFontW(-K(28), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        auto add = [&](const wchar_t* cls, const wchar_t* t, DWORD st, int x, int y, int cw, int ch, int id) {
            HWND c = CreateWindowExW(0, cls, t, WS_CHILD | WS_VISIBLE | st, K(float(x)), K(float(y)), K(float(cw)), K(float(ch)), s_naming.window,
                                     reinterpret_cast<HMENU>(intptr_t(id)), instance, nullptr);
            SendMessageW(c, WM_SETFONT, WPARAM(font), TRUE);
            theme::Style(c);
            return c;
        };
        add(L"STATIC", L"Its name on the game's mask screen:", SS_LEFT, 30, 20, 700, 40, 0);
        HWND edit = add(L"EDIT", text.c_str(), WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 30, 68, 700, 46, kNameEdit);
        SendMessageW(edit, EM_SETLIMITTEXT, 28, 0);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        add(L"BUTTON", L"Save", WS_TABSTOP | BS_DEFPUSHBUTTON, 30, 145, 200, 56, IDOK);
        if (again)
            add(L"BUTTON", L"Save as a new mask", WS_TABSTOP, 245, 145, 270, 56, kNameNew);
        add(L"BUTTON", L"Cancel", WS_TABSTOP, 530, 145, 200, 56, IDCANCEL);
        EnableWindow(s.window, FALSE);
        ShowWindow(s_naming.window, SW_SHOW);
        SetFocus(edit);
        MSG msg;
        while (!s_naming.done)
        {
            if (GetMessageW(&msg, nullptr, 0, 0) <= 0)
            {
                PostQuitMessage(int(msg.wParam));
                break;
            }
            if (!IsDialogMessageW(s_naming.window, &msg))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        EnableWindow(s.window, TRUE);
        DestroyWindow(s_naming.window);
        DeleteObject(font);
        SetForegroundWindow(s.window);
        text = s_naming.text;
        return s_naming.result;
    }

    // ---- Saving and deleting ----
    // How many downloads the game has listed once it has read every pack: one for each
    // mask and arena in their info.xml, and one for its own Xbox 360 mask. It opens no
    // further pack once it has 15 (sub_8291C5E8), so the last ones would be missing.
    inline int DownloadsListed()
    {
        int listed = 1;
        std::error_code ec;
        for (fs::directory_iterator it(s.content, ec), end; !ec && it != end; it.increment(ec))
        {
            const mask::Bytes b = mask::ReadFile(it->path() / "info.xml");
            const std::string text(b.begin(), b.end());
            for (const char* entry : { "<TexturePack ", "<Level " })
                for (size_t at = 0; (at = text.find(entry, at)) != std::string::npos; at++)
                    listed++;
        }
        return listed;
    }
    inline void Save()
    {
        if (!s.loaded)
            return;
        int number = s.bases[size_t(s.base)].number;
        std::error_code ec;
        auto unused = [&] {
            for (int i = 1; i < 100; i++)
                if (!fs::exists(s.content / mask::PackFolder(i), ec))
                    return i;
            return 0;
        };
        std::wstring name = number ? s.name : L"My mask " + std::to_wstring(unused());
        const int how = AskName(name, number != 0);
        if (!how)
            return;
        const bool fresh = !number || how == kNameNew;
        if (fresh && DownloadsListed() >= 15)
        {
            Say(L"The game has no room for another mask: it loads 14 downloads at most, and each mask and each arena is one."
                L"\n\nDelete one of your masks first, or save over it.", MB_ICONWARNING);
            return;
        }
        if (fresh && !(number = unused()))
        {
            Say(L"There are already 99 masks of your own. Delete one first.", MB_ICONWARNING);
            return;
        }
        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        std::string utf8(size_t(WideCharToMultiByte(CP_UTF8, 0, name.data(), int(name.size()), nullptr, 0, nullptr, nullptr)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, name.data(), int(name.size()), utf8.data(), int(utf8.size()), nullptr, nullptr);
        std::string why;
        const mask::Bytes model = s.model.Repainted(s.easel.sheets[0].colours);
        const bool ok = mask::WritePack(s.content, number, utf8, std::u16string(name.begin(), name.end()), model, s.easel.Portrait(), why);
        Redraw();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        if (!ok)
        {
            if (fresh)   // half a mask would trouble the game
                fs::remove_all(s.content / mask::PackFolder(number), ec), fs::remove(s.content / (mask::PackFolder(number) + ".name"), ec);
            Say(std::wstring(why.begin(), why.end()) + L". Is the disk full, or the game running?", MB_ICONWARNING);
            return;
        }
        const bool noted = SaveNotes(number);
        s.dirty = false;
        s.name = name;
        FindBases();
        for (size_t i = 0; i < s.bases.size(); i++)
            if (s.bases[i].number == number)
                s.base = int(i);
        ListBases();
        ShowState();
        Say(name + L" is in the game.\n\nStart the game (or restart it) and choose it on the mask screen." +
                (noted ? L"" : L"\n\nIts paint couldn't be kept apart, so later changes start from the finished colours."), MB_ICONINFORMATION);
    }
    inline void Delete()
    {
        const int number = s.bases[size_t(s.base)].number;
        if (!number || Say(L"Delete " + s.name + L"?\n\nIt goes from the game too.", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return;
        std::error_code ec;
        fs::remove_all(s.content / mask::PackFolder(number), ec);
        if (ec)
        {
            Say(L"The mask couldn't be deleted. Is the game running?", MB_ICONWARNING);
            return;
        }
        fs::remove(s.content / (mask::PackFolder(number) + ".name"), ec);
        fs::remove(NotesOf(number), ec);
        FindBases();
        s.base = 0;
        LoadBase(0);
        ListBases();
        SetFocus(Item(kBase));
    }

    // ---- Rick ----
    inline void LoadRick()
    {
        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        std::string why;
        rick::Rick model;
        s.loaded = model.LoadBody(mask::ReadFile(s.disc / "data" / "characters" / "rick_havok" / "xbox360" / "rick.nif"), why);
        if (s.loaded)
        {
            s.easel.Show(std::move(model.parts), std::move(model.sheets));
            rick::Paint saved;
            if (saved.Load(rick::PaintFile(s.hdd)))
            {
                s.easel.looks = saved.looks;
                for (size_t i = 0; i < s.easel.sheets.size(); i++)
                    s.easel.sheets[i].paint = std::move(saved.paint[i]);
                s.easel.Refresh();
            }
        }
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        ShowState();
        Redraw();
    }
    inline void SaveRick()
    {
        if (!s.loaded)
            return;
        rick::Paint now;
        now.looks = s.easel.looks;
        for (size_t i = 0; i < now.paint.size(); i++)
            now.paint[i] = s.easel.sheets[i].paint;
        if (!now.Save(rick::PaintFile(s.hdd)))
        {
            Say(L"Rick's look couldn't be saved. Is the disk full?", MB_ICONWARNING);
            return;
        }
        s.dirty = false;
        ShowState();
        Say(L"Rick's new look is saved.\n\nStart the game (or restart it) to see it. The first start after a change takes a moment longer.", MB_ICONINFORMATION);
    }
    inline void DeleteRick()
    {
        if (Say(L"Put Rick back as he was in the game?\n\nYour colours and paint for him are deleted.", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return;
        std::error_code ec;
        fs::remove(rick::PaintFile(s.hdd), ec);
        if (ec)
        {
            Say(L"Rick's look couldn't be deleted. Is the game running?", MB_ICONWARNING);
            return;
        }
        fs::remove_all(s.hdd / "rick" / "game", ec);   // the copies made for the game
        s.easel.looks = {};
        s.dirty = false;
        LoadRick();
        SetFocus(Item(kBase));
    }

    // ---- The view ----
    // Of the brush, in the model's size. On Rick it's finer the closer you look.
    inline float Radius()
    {
        const float size = 0.0014f * float(Value(kSize));
        return s.rick ? (0.002f + size) / s.easel.camera.zoom : 0.006f + size;
    }
    inline float PictureWide() { return Radius() * 5 * s.easel.camera.size * s.easel.camera.Scale(); }   // in drawn pixels
    inline void PaintView(HWND h, HDC dc)
    {
        RECT r;
        GetClientRect(h, &r);
        ui::Canvas c(r.right, r.bottom);
        RECT at = r;
        MapWindowPoints(h, s.window, reinterpret_cast<POINT*>(&at), 2);
        if (ui::s_wall)
            BitBlt(c.dc, 0, 0, c.w, c.h, ui::s_wall->dc, at.left, at.top, SRCCOPY);
        if (!s.loaded)
        {
            ui::Text(c, ui::Face::Plain, 28, c.w / 2, c.h / 2 - K(20), c.w - K(20), ui::kBone,
                     s.rick ? L"Rick's model isn't there." : s.bases.empty() ? L"No masks to start from yet." : L"This mask can't be used.", TA_CENTER);
            if (s.rick)
                ui::Text(c, ui::Face::Plain, 22, c.w / 2, c.h / 2 + K(20), c.w - K(20), ui::kAsh, L"Set the game up first.", TA_CENTER);
            else if (s.bases.empty())
                ui::Text(c, ui::Face::Plain, 22, c.w / 2, c.h / 2 + K(20), c.w - K(20), ui::kAsh, L"Set the game up first, or add masks with General > DLC.", TA_CENTER);
            BitBlt(dc, 0, 0, c.w, c.h, c.dc, 0, 0, SRCCOPY);
            return;
        }
        if (s.stale)
        {
            // Twice the size for smooth edges, but not while it moves.
            s.more = s.painting || s.turning ? 1 : 2;
            s.easel.camera.w = c.w * s.more, s.easel.camera.h = c.h * s.more;
            s.easel.Draw(s.drawn);
            s.stale = false;
        }
        GdiFlush();
        const int more = s.more;
        for (int y = 0; y < c.h; y++)
            for (int x = 0; x < c.w; x++)
            {
                int sum[4] = {};
                for (int j = 0; j < more; j++)
                    for (int i = 0; i < more; i++)
                    {
                        const uint8_t* p = s.drawn.At(x * more + i, y * more + j);
                        if (p[3])
                            sum[0] += p[0], sum[1] += p[1], sum[2] += p[2], sum[3]++;
                    }
                // Close up it is larger than the view: fade into the wall at the edges.
                const float edge = std::min(1.0f, (std::min({ x, y, c.w - 1 - x, c.h - 1 - y }) + 1) / (24 * ui::s_k));
                if (sum[3])
                    c.Blend(x, y, RGB(sum[0] / sum[3], sum[1] / sum[3], sum[2] / sum[3]), edge * float(sum[3]) / float(more * more));
            }
        // Where the paint will go.
        if (s.inside && !s.turning)
        {
            const int tool = Value(kTool);
            if (tool == kThrow && s.picture)
            {
                const float wide = PictureWide() / more, tall = wide * s.picture.h / s.picture.w;
                const float x0 = s.last.x - wide / 2, y0 = s.last.y - tall / 2;
                for (int y = std::max(0, int(y0)); y < std::min(c.h, int(y0 + tall)); y++)
                    for (int x = std::max(0, int(x0)); x < std::min(c.w, int(x0 + wide)); x++)
                    {
                        const int u = std::clamp(int((x + 0.5f - x0) / wide * s.picture.w), 0, s.picture.w - 1);
                        const int v = std::clamp(int((y + 0.5f - y0) / tall * s.picture.h), 0, s.picture.h - 1);
                        const uint8_t* p = s.picture.At(u, v);
                        c.Blend(x, y, RGB(p[0], p[1], p[2]), p[3] / 255.0f * 0.65f);
                    }
            }
            else if (tool != kThrow)
            {
                const float ring = std::max(2.0f, Radius() * s.easel.camera.size * s.easel.camera.Scale() / more);
                const COLORREF ink = tool == kRub ? RGB(255, 255, 255) : Rgb(s.colour);
                for (int y = int(s.last.y - ring - 3); y <= int(s.last.y + ring + 3); y++)
                    for (int x = int(s.last.x - ring - 3); x <= int(s.last.x + ring + 3); x++)
                    {
                        const float d = std::abs(std::hypot(float(x - s.last.x), float(y - s.last.y)) - ring);
                        c.Blend(x, y, RGB(0, 0, 0), blood::Clamp01(2.4f - d) * 0.8f);
                        c.Blend(x, y, ink, blood::Clamp01(1.4f - d));
                    }
            }
        }
        BitBlt(dc, 0, 0, c.w, c.h, c.dc, 0, 0, SRCCOPY);
    }
    inline void Turn(float yaw, float pitch)
    {
        s.easel.camera.yaw += yaw;
        s.easel.camera.pitch = std::clamp(s.easel.camera.pitch + pitch, -1.4f, 1.4f);
        Redraw();
    }
    inline void Wheel(int delta, POINT screen)   // closer to what is under the mouse
    {
        if (!s.loaded || s.painting)
            return;
        ScreenToClient(s.view, &screen);
        mask::Camera& cam = s.easel.camera;
        static mask::Vec home;
        if (cam.zoom <= 1)
            home = cam.centre;
        const mask::Vec at{ float(screen.x * s.more), float(screen.y * s.more), 0 }, before = cam.Unproject(at);
        cam.zoom = std::clamp(cam.zoom * std::pow(1.2f, delta / 120.0f), 1.0f, s.rick ? 14.0f : 5.0f);
        const mask::Vec after = cam.Unproject(at);
        if (cam.zoom <= 1.001f)
            cam.zoom = 1, cam.centre = home;
        else
            cam.centre = { cam.centre.x + before.x - after.x, cam.centre.y + before.y - after.y, cam.centre.z + before.z - after.z };
        Redraw();
    }
    inline LRESULT CALLBACK ViewProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
    {
        const POINT at{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        auto colours = [&] {
            s.dirty = true;
            s.easel.RefreshPainted();
            Redraw();
        };
        switch (msg)
        {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            PaintView(h, dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        {
            SetFocus(h);
            s.last = at, s.inside = true;
            if (!s.loaded || s.painting || s.turning)
                return 0;
            mask::Vec hit;
            const float x = (at.x + 0.5f) * s.more, y = (at.y + 0.5f) * s.more;
            if (msg == WM_RBUTTONDOWN || !s.easel.Hit(x, y, hit))
                s.turning = true;
            else if (Value(kTool) == kThrow)
            {
                if (!s.picture && !ChoosePicture())
                    return 0;
                s.easel.Begin();
                s.easel.Throw(s.picture, x, y, PictureWide(), Value(kBoth) != 0);
                colours();
                ShowState();
                return 0;
            }
            else
            {
                s.painting = true;
                s.easel.Begin();
                s.easel.Dab(hit, Radius(), s.colour, Value(kTool) == kRub, Value(kBoth) != 0);
                colours();
            }
            SetCapture(h);
            return 0;
        }
        case WM_MOUSEMOVE:
        {
            if (!s.inside)
            {
                TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, h, 0 };
                TrackMouseEvent(&t);
                s.inside = true;
            }
            const POINT before = s.last;
            s.last = at;
            if (s.painting)
            {
                const float m = float(s.more);
                s.easel.Stroke((before.x + 0.5f) * m, (before.y + 0.5f) * m, (at.x + 0.5f) * m, (at.y + 0.5f) * m, Radius(), s.colour,
                               Value(kTool) == kRub, Value(kBoth) != 0);
                colours();
            }
            else if (s.turning)
                Turn(float(at.x - before.x) * 0.010f, float(at.y - before.y) * 0.008f);
            else
                InvalidateRect(h, nullptr, FALSE);   // only the ring moves
            UpdateWindow(h);
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            if (s.painting || s.turning)
                ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            if (s.painting || s.turning)
            {
                s.painting = s.turning = false;
                ShowState();
                Redraw();
            }
            return 0;
        case WM_MOUSELEAVE:
            s.inside = false;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_LEFT || wp == VK_RIGHT)
                Turn(wp == VK_LEFT ? -0.15f : 0.15f, 0);
            else if (wp == VK_UP || wp == VK_DOWN)
                Turn(0, wp == VK_UP ? -0.12f : 0.12f);
            else if (wp == 'Z' && GetKeyState(VK_CONTROL) < 0 && !s.painting)
                PostMessageW(s.window, WM_COMMAND, kUndo, 0);
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    // ---- The page ----
    inline void Close()
    {
        if (!IsOpen())
            return;
        ui::Light(nullptr);
        launcher_pad::s_host.tabEnter = s.padEnter;
        for (HWND h : s.rows)
            DestroyWindow(h);
        for (HWND h : s.hidden)
            ShowWindow(h, SW_SHOW);
        const std::function<void()> closed = s.closed;
        s = {};
        if (closed)
            closed();
    }
    inline void Back()
    {
        if (MayLeave())
            Close();
    }
    // content: the game's DLC folder; disc: the extracted disc, or empty; masks: for our notes.
    // rick: Rick's page instead, with his paint in `hdd`. closed: puts the launcher's own page back.
    inline void Open(HWND window, const fs::path& content, const fs::path& disc, const fs::path& hdd, bool rick, std::function<void()> closed)
    {
        if (IsOpen())
            return;
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        static bool registered = false;
        if (!registered)
        {
            WNDCLASSEXW wc{ sizeof(wc) };
            wc.style = CS_DBLCLKS;
            wc.lpfnWndProc = ViewProc;
            wc.hInstance = instance;
            wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
            wc.lpszClassName = L"SplatterhouseMaskView";
            RegisterClassExW(&wc);
            registered = true;
        }
        s = {};
        s.window = window, s.content = content, s.disc = disc, s.masks = hdd / L"masks", s.hdd = hdd, s.rick = rick, s.closed = std::move(closed);
        for (HWND h = GetWindow(window, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT))
            if (h != ui::s_help && (GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE))
                s.hidden.push_back(h);
        for (HWND h : s.hidden)
            ShowWindow(h, SW_HIDE);
        ui::PaintSection(rick ? L"Rick's look" : L"Mask maker");
        s.view = CreateWindowExW(0, L"SplatterhouseMaskView", L"", WS_CHILD | WS_VISIBLE, K(20), K(318), K(668), K(640), window,
                                 reinterpret_cast<HMENU>(intptr_t(kView)), instance, nullptr);
        s.rows.push_back(s.view);

        float y = gore::kRowY;
        auto row = [&](Kind kind, int id, const wchar_t* label, const wchar_t* help) {
            HWND h = ui::Make(window, kind, id, label, gore::kRowX, y, gore::kRowW, gore::kRowH, help);
            y += gore::kRowH;
            s.rows.push_back(h);
            return Data(h);
        };
        auto slider = [&](int id, const wchar_t* label, int lo, int hi, int v, const wchar_t* help) {
            ui::RowData* d = row(Kind::Slider, id, label, help);
            d->lo = lo, d->hi = hi, d->value = v, d->suffix = L"%";
            return d;
        };
        if (rick)
        {
            ui::RowData* part = row(Kind::List, kBase, L"Part to colour", L"Which part of Rick the three rows below are for. The brush paints on all of him.");
            part->items = { L"Skin", L"Jeans", L"Shoes" };
            part->changed = [] {
                s.group = Value(kBase);
                ShowState();
            };
        }
        else
            row(Kind::List, kBase, L"Start from", L"The mask to paint on: one you have, or one you made here. The game's own masks are never changed.")->changed = [] {
            const int pick = Value(kBase);
            if (pick != s.base && MayLeave())
                LoadBase(pick);
            else
                SetValue(kBase, s.base);
        };
        row(Kind::Button, kTint, rick ? L"Its colour" : L"Mask colour", rick ? L"Dyes the whole part. Its folds and shadows stay." : L"Dyes the whole mask. Its cracks and shadows stay.");
        slider(kStrength, L"Colour strength", 0, 100, 0, L"How much of the colour is used. 0% is as it was in the game.")->changed = [] {
            LookNow().strength = Value(kStrength);
            Changed();
        };
        slider(kBright, L"Brightness", 30, 200, 100, rick ? L"Makes the whole part darker or lighter." : L"Makes the whole mask darker or lighter.")->changed = [] {
            LookNow().brightness = Value(kBright);
            Changed();
        };
        ui::RowData* tool = row(Kind::List, kTool, L"Tool", rick ? L"Drag on Rick to use it. Drag beside him, or with the right button, to turn him. The wheel zooms."
                                                                : L"Drag on the mask to use it. Drag beside the mask, or with the right button, to turn it. The wheel zooms.");
        tool->items = { L"Paint", L"Rub paint out", L"Put on a picture" };
        tool->changed = [] {
            if (Value(kTool) == kThrow && !s.picture && !ChoosePicture())
                SetValue(kTool, kBrush);
            Redraw();
        };
        row(Kind::Button, kPaint, L"Paint colour", L"The colour of the brush.");
        slider(kSize, L"Brush / picture size", 1, 100, 22, L"How big the brush is, or the picture you put on.")->changed = [] { Redraw(); };
        row(Kind::Check, kBoth, L"Both sides at once", L"What you paint on one half also goes on the other.");
        row(Kind::Button, kPicture, L"Picture", L"A picture of yours to put on: a tattoo, a logo. A PNG with a see-through background works best.")->button = L"Choose";
        row(Kind::Button, kUndo, L"Undo", L"Takes back the last stroke or picture (Ctrl+Z).")->button = L"Take back";
        s.rows.push_back(ui::Make(window, Kind::Foot, kBack, L"Back", 40, 980, 220, 62, L"Back to the launcher's options."));
        s.rows.push_back(ui::Make(window, Kind::Foot, kAgain, L"Start over", 290, 980, 260, 62, L"Takes off all the paint and the colour."));
        s.rows.push_back(ui::Make(window, Kind::Foot, kDelete, rick ? L"Original Rick" : L"Delete mask", 580, 980, 280, 62,
                                 rick ? L"Deletes your look for Rick: he is as the game has him again." : L"Deletes this mask of yours, here and in the game."));
        s.rows.push_back(ui::Make(window, Kind::Play, kSave, L"Save", 1440, 936, 450, 140, 
                                 rick ? L"Puts this look on Rick in the game." : L"Gives the mask a name and puts it in the game, beside your other masks."));

        s.padEnter = launcher_pad::s_host.tabEnter;
        launcher_pad::s_host.tabEnter = VK_RETURN;   // A opens the first row, too
        ui::s_sectionHelp = rick ? L"Drag on Rick to paint. Drag beside him, or with the right button, to turn him. The wheel zooms."
                                 : L"Drag on the mask to paint it. Drag beside it, or with the right button, to turn it. The wheel zooms.";
        ui::s_lit = nullptr;
        SetWindowTextW(ui::s_help, ui::s_sectionHelp.c_str());
        if (rick)
            LoadRick();
        else
        {
            FindBases();
            ListBases();
            LoadBase(0);
        }
        InvalidateRect(window, nullptr, TRUE);
        SetFocus(Item(kTool));
    }
    // For the window's WM_COMMAND: true if it was one of ours.
    inline bool Command(int id)
    {
        if (!IsOpen())
            return false;
        switch (id)
        {
        case kTint:
            if (PickColour(kTint, LookNow().tint))
            {
                if (LookNow().strength < 10)
                    LookNow().strength = 85;   // or nothing would be seen of it
                Changed();
            }
            return true;
        case kPaint:
            if (PickColour(kPaint, s.colour))
            {
                SetValue(kTool, kBrush);
                ShowState();
            }
            return true;
        case kPicture: ChoosePicture(); return true;
        case kUndo:
            if (s.easel.CanUndo())
            {
                s.easel.Undo();
                Changed();
            }
            return true;
        case kAgain:
            if (s.loaded)
            {
                s.easel.Begin();
                s.easel.ClearPaint();
                for (mask::Look& l : s.easel.looks)
                    l.strength = 0, l.brightness = 100;
                Changed();
            }
            return true;
        case kDelete: s.rick ? DeleteRick() : Delete(); return true;
        case kSave: s.rick ? SaveRick() : Save(); return true;
        case kBack:
        case IDCANCEL: Back(); return true;
        }
        return id >= kBase && id <= kView;
    }
}
