# PSVIETHOA Thuyết Minh trên PS5: ghi chép tiến độ

Tài liệu bàn giao kỹ thuật và kiến trúc hệ thống của dự án.
Cập nhật ngày 2026-12-12.

---

## 1. Mục tiêu và ràng buộc

**Mục tiêu.** Công cụ "thuyết minh" chạy hoàn toàn trên PS5. Nó chụp khung hình game,
nhận dạng chữ (OCR) trong các vùng người dùng chọn, rồi đọc to bằng giọng Việt VieNeu.
Mọi cài đặt làm qua trang web trong mạng LAN do chính PS5 phục vụ. Không cần app trên PC.

**Ràng buộc bắt buộc**

- **Không dùng etaHEN, không dùng libhijacker.** Máy người dùng chạy elfldr + kstuff + ps5debug-NG.
- **Dự án phi thương mại**, sẽ đăng công khai trên GitHub. Chỉ dùng model hoặc mã có giấy phép
  cho phép phân phối lại phi thương mại, và luôn kèm file LICENSE và ghi công cạnh từng model.
  Mã của dự án theo GPL-3.0-or-later.
- **Payload phải nhẹ.** Overlay chỉ hiện app, kiểm tra tài nguyên và bật engine. Phần nặng
  (engine và model) do người dùng tự chép vào `/data/thuyetminh`.
- **Nâng cấp từ overlay có sẵn.** Thuyết minh là tính năng thêm vào overlay PSVIETHOA
  (gốc là smoxa/ps5-new-overlay, GPL-3.0). Không làm một app riêng.
- **App trong Đa phương tiện.** Khi nạp payload phải có tile "PSVIETHOA Thuyết Minh" ở mục Media.
- **Chỉnh vùng đọc kiểu PSTranslate**, ngay trên TV: khung xanh lá, nhãn tên, tay nắm ở 4 góc,
  thanh hướng dẫn phía trên.
- **Chế độ debug "Khung vùng"**: vẽ khung vàng nét đứt kèm tên vùng lên màn hình game.

---

## 2. Môi trường

| Thứ | Giá trị |
|---|---|
| PS5 | 192.168.100.249, firmware 10.20 |
| elfldr | cổng 9021 (gửi ELF thô qua TCP) |
| FTP | cổng 2121, anonymous (`curl ftp://192.168.100.249:2121/...`) |
| ps5debug-NG | cổng 744 (đôi khi tắt sau khi khởi động lại) |
| Web overlay | cổng 8386 (chạy trong SceShellUI) |
| Dịch vụ cheat của overlay | 127.0.0.1:8387 |
| Engine thuyết minh | cổng 8390 (HTTP) |
| SDK | ps5-payload-sdk v0.50 ở `D:\ps5sdk` (không có `libm`) |
| Trình biên dịch | LLVM/clang 23 ở `C:\Program Files\LLVM\bin`, target `x86_64-sie-ps5` |
| Python | gọi với `python -I` cho script dự án |

Ghi chú build trên Windows, không cần WSL:

- Gọi `clang` để biên dịch và `ld.lld` để link trực tiếp. Driver clang hỏng khi đường dẫn có
  dấu cách ("Program Files").
- Với file C++, **bỏ** `-isystem target/include`, vì `<cmath>` của libc++ dùng `include_next`.
  Dùng `-stdlib++-isystem` thay vào.

---

## 3. Kiến trúc

```
PS5
├─ psvh_overlay.elf  (gửi qua elfldr, ~1.1 MB)
│   ├─ LOADER (tiến trình thường)
│   │   ├─ tiêm PAYLOAD vào SceShellUI
│   │   ├─ dịch vụ cheat 127.0.0.1:8387, DNS
│   │   ├─ tile PSVIETHOA.COM (FAKE08585) + tile "PSVIETHOA Thuyết Minh" (FAKE08390)
│   │   └─ [MỚI] psvh_tm_launch: kiểm tra /data/thuyetminh → báo thiếu file
│   │             hoặc gửi /data/thuyetminh/tm_engine.elf cho elfldr 127.0.0.1:9021
│   └─ PAYLOAD (trong SceShellUI, Mono/PUI)
│       ├─ web 8386 (có tab mới "Thuyết minh", #tm)
│       ├─ menu cheat trên TV
│       └─ [MỚI] psvh_tm_overlay: khung vàng debug + trình chỉnh vùng bằng tay cầm
│                 (hỏi engine qua 127.0.0.1:8390 /api/tm/overlay.txt)
│
└─ /data/thuyetminh/tm_engine.elf  (~5.9 MB, tiến trình riêng, cổng 8390)
    ├─ tm_capture : đọc khung hình từ bộ nhớ SceAvCapture
    ├─ tm_ocr     : ONNX Runtime 1.32 (bản build rút gọn) + PP-OCRv5 det + VieSVTR rec
    ├─ tm_tts     : hiện là STUB (VieNeu chưa port)
    └─ tm_service : HTTP API, theo dõi vùng, lưu cấu hình/profile theo game
```

**Vì sao tách engine khỏi overlay.** Gửi một ELF 23 MB (ORT đầy đủ) qua elfldr đã làm **sập
cả PS5**, trước cả khi vào `main`. Engine bản ORT rút gọn chỉ còn 5,9 MB và chạy ổn.

---

## 4. Bản đồ file

```
build.py                      build engine/capture/ocrtest + gửi ELF (send()) — target: capture | engine | ocrtest
cmake/ps5_toolchain.cmake     toolchain CMake để cross-build ONNX Runtime cho PS5
assets/tm_icon0.png           icon 512x512 của tile Thuyết Minh
assets/psvh_logo.png
payload/capture/main.c        payload thử nghiệm cũ v0.2.0 (MJPEG 15 fps) — đã chứng minh cách chụp
tools/ocr_ref.py              pipeline OCR tham chiếu trên PC (để so kết quả)
tools/ort/required_operators.config   danh sách op của model OCR + VieNeu (cho bản ORT rút gọn)
tools/ort/ort_ps5.patch       các sửa đổi mã nguồn ORT v1.32.0 để build cho PS5
tools/ps5dbg.py, tools/venc_frames.py   công cụ RE qua ps5debug-NG
models/ocr/ort/               det.ort, rec.ort, README_MODELS.txt, LICENSE_VieSVTR.txt
models/tts/vieneu_nano/       config.json, constants.npz, ort/*.ort (4 graph)
release/                      bộ phát hành: psvh_overlay.elf, thuyetminh/, HUONG_DAN.txt

overlay/                      mã overlay PSVIETHOA (bản sao, đã sửa)
  build_overlay.py            build overlay: python -I -X utf8 build_overlay.py --src . --out ../build/overlay
  loader/main.c               [sửa] gọi psvh_tm_install_tile() trong luồng tile, psvh_tm_autostart() sau đó
  loader/psvh_tile.c/.h       [sửa] thêm psvh_tile_install_custom(title_id, icon, param, ...)
  loader/psvh_tm_launch.c/.h  [mới] tile Thuyết Minh + kiểm tra tài nguyên + bật engine
  loader/psvh_tm_assets.h     [mới, tự sinh] icon0.png + param.json của FAKE08390
  payload/main.cpp            [sửa] PsvhTmRoots trên stack; psvh_tm_overlay_tick() mỗi nhịp 50 ms; destroy ở 3 chỗ
  payload/psvh_tm_overlay.cpp/.hpp [mới] khung debug + trình chỉnh vùng trên TV
  payload/psvh_pad.cpp        [sửa] cache trạng thái tay cầm 25 ms (menu cheat và trình chỉnh vùng cùng đọc)
  payload/web_server.cpp      [sửa] tab "Thuyết minh"
  thuyetminh/                 mã ENGINE
    API.md                    hợp đồng HTTP cổng 8390 (đọc file này trước khi sửa web/overlay)
    tm_engine_main.cpp        main, boot marker, jailbreak tiến trình, thông báo
    tm_service.cpp/.h         HTTP server, luồng theo dõi vùng, cấu hình, log
    tm_capture.c/.h           đọc khung hình SceAvCapture
    tm_ocr.cpp/.h             OCR bằng ORT
    tm_tts.h, tm_tts_stub.cpp giao diện TTS + stub
    test_ocr_main.cpp         payload thử OCR (bản 23 MB từng làm sập máy, KHÔNG dùng lại)
```

---

## 5. Chi tiết kỹ thuật

### 5.1 Chụp khung hình (tm_capture.c)

- Nguồn là tiến trình `SceAvCapture`, mapping `/physhm_venc_gpu_r_*`. Mapping này chứa **10 khung
  NV12 1080p** của bộ mã hoá video (ghi hình nền).
- **Mặt phẳng Y** có pitch 2048 và 1088 hàng. Ảnh được xếp theo **ô 16×16 byte**, đi trái sang
  phải trong từng dải 16 hàng (một dải = 2048×16 = 32 KB).
- **Đọc bộ nhớ:** dùng `mdbg_copyout(pid, va, buf, len)`. Nếu lỗi thì đi bảng trang qua DMAP:
  `kernel_copyout` cộng với dò PML4 của vmspace.
- **Tìm vùng nhớ (`locate()`):** lấy mapping lớn nhất (≥ 4 khung) mà `looks_like_luma()` chấp nhận.
  Hàm này đo trung bình |chênh lệch dọc| trong ô ở dải thứ 30, đạt khi < 24.
- **Khung mới nhất (`track_newest()`):** băm FNV các mẫu 2 KB của từng slot, slot vừa đổi là slot
  mới nhất.
- **`tm_cap_grab_rows(y0,y1)`:** chỉ đọc các dải chứa vùng cần OCR, rồi gỡ xếp ô ra bộ đệm luma tuyến tính.
- **Màn hình chính không có khung hình.** Khi đang ở home, `locate()` báo "không thấy bộ đệm
  khung hình". Phải **mở game** mới thử được phần chụp.
- Payload `payload/capture` (v0.2.0) đã chứng minh xem trước MJPEG đạt 15 fps.
- Kênh màu (chroma) chưa giải: chỉ dùng ảnh xám, đủ cho OCR.

### 5.2 OCR (tm_ocr.cpp)

**Phát hiện dòng chữ: PP-OCRv5 mobile det** (Apache-2.0)
- Cạnh dài ≤ 960, hai cạnh là bội số của 32, chuẩn hoá ImageNet, ảnh xám nhân ra 3 kênh.
- Ngưỡng 0.3, thành phần liên thông 4 hướng, điểm hộp ≥ 0.6, nới hộp (unclip) 1.6.

**Nhận dạng: VieSVTR v7** (CC BY-NC 4.0)
- Cao 64, rộng làm tròn bội số 4 (tối đa 1600), chuẩn hoá về [-1, 1].
- Giải mã CTC tham lam trên 229 ký tự VietOCR; blank = 0.

**Model trên PS5:** `/data/thuyetminh/models/ocr/{det.ort,rec.ort}`, dạng `.ort` (ORT format),
nạp với `session.load_model_format=ORT`.

**API:**
- `tm_ocr_init(dir, threads)`
- `tm_ocr_run(gray, w, h, pitch, out, max, timing)`: khoá bằng mutex, bọc try/catch.

Đã đối chiếu độ chính xác trên PC với một khung hình PS5 thật (`tools/ocr_ref.py`).
Model `.ort` cho kết quả khớp model ONNX gốc.

### 5.3 Engine (tm_service.cpp, tm_engine_main.cpp)

**Khởi động**
- Ghi dấu vào `/data/thuyetminh/boot.txt` bằng syscall thô và `fsync`, đồng thời in ra klog.
  Mốc `1` được ghi trong constructor(101), tức là trước static init của ORT.
- Các mốc: `1 loaded`, `2 main`, `3 jailbreak ok`, `4 service up` hoặc `4 port busy`, `5 exit`.
- Jailbreak chính tiến trình: ucred 0x04/0x08/0x0C/0x14 = 0, 0x60/0x68 = -1, 0x83 = 0x80.

**Dịch vụ:** yêu cầu engine cũ tắt, mở HTTP 8390, rồi chạy luồng init nạp OCR (2 luồng) và TTS.

**Luồng theo dõi vùng**
- Đổi game: kiểm tra 2 giây một lần bằng `sceKernelGetAppInfo`, bỏ qua title NPXS.
- Chỉ chụp dải hàng của các vùng đang bật.
- Lấy mẫu mỗi 4 pixel. Coi là "đứng yên" khi chênh trung bình ≤ 1.5 trong `stable_ms`.
  OCR lại khi mẫu khác lần OCR trước > 2.0. Độ tương phản < 6 coi là vùng trống.
- Ghép các dòng có conf ≥ `min_conf`. Chỉ đọc khi độ giống với câu vừa đọc < 0.85
  (khoảng cách sửa theo code point, bỏ hoa/thường và dấu cách). Sau 3 giây trống thì quên câu cũ.

**Mặc định:** `enabled=false` (người dùng bật trên web), `debug=1`, speed 1.0, volume 80,
min_conf 0.80, stable_ms 250, hz 15.

**Lưu trữ:** `/data/thuyetminh/config.ini` và `/data/thuyetminh/profiles/<TITLEID|default>.ini`.
Log ghi vào `/data/thuyetminh/engine.log` (xoay vòng ở 512 KB, có `fsync`).

**HTTP:** xem `overlay/thuyetminh/API.md`.
- Hình: `/stream.mjpg`, `/frame.jpg`.
- JSON: `/api/tm/state`, POST `/api/tm/{config,regions,ocr,edit,speak,clearlog,quit}`.
- API dạng chữ cho overlay:
  - `GET /api/tm/overlay.txt`
  - POST `/api/tm/overlay/{region,add,del,edit}`
- Mọi phản hồi có CORS; OPTIONS trả 204.

### 5.4 Overlay: phần đã thêm

**Tab web "Thuyết minh"** (`web_server.cpp`, `#tm`)
- Xem trước MJPEG từ `:8390`.
- Kéo thả và đổi cỡ vùng theo toạ độ 1920×1080.
- Nút: Thêm vùng / Lưu vùng / Hoàn tác / Chỉnh trên TV.
- Mỗi vùng có nút "Đọc thử", thêm thẻ cài đặt và thẻ log.
- Khi engine không chạy, trang báo chép thư mục `thuyetminh` vào `/data/` rồi nạp lại overlay.

**Tile thứ hai** (`psvh_tm_launch.c`)
- `FAKE08390` "PSVIETHOA Thuyết Minh", `applicationCategoryType` 66048,
  `deeplinkUri` `http://127.0.0.1:8386/#tm`.
- Ghi vào `/user/app/FAKE08390/sce_sys/`, rồi gọi `sceAppInstUtilAppInstallTitleDir` (dlopen).
- Cần authid cao, nên phải gọi trong luồng tile của loader, trước `restore_authid`.
- Nếu `param.json` đã có thì bỏ qua, vì đăng ký lại có thể treo.

**Kiểm tra tài nguyên và bật engine** (`psvh_tm_autostart`, luồng riêng)
- File bắt buộc: `tm_engine.elf`, `models/ocr/det.ort`, `models/ocr/rec.ort`.
- Thiếu file: gửi thông báo trên PS5, liệt kê file thiếu.
- Đủ file và cổng 8390 chưa mở: đọc `tm_engine.elf`, gửi nguyên file qua TCP tới elfldr 127.0.0.1:9021.

**Vẽ trên TV** (`psvh_tm_overlay.cpp`)
- Chỉ hoạt động khi có RootWidget của scene Game.
- Hỏi `/api/tm/overlay.txt` 2 lần mỗi giây (timeout 300 ms, không treo nếu engine chết).
- **Debug:** khi `enabled=1` và `debug=1` (và menu cheat đang đóng), mỗi vùng bật được vẽ khung
  vàng nét đứt dày 3 px kèm tên. Chỉ vẽ lại khi chữ ký FNV của vùng đổi.
- **Trình chỉnh vùng:** mở bằng cách giữ L3+R3 khoảng 1 giây, hoặc khi web đặt `editing=1`.
  - Khung xanh #22C55E nền mờ 14%, 4 tay nắm, chip tên, thanh hướng dẫn 3 dòng.
    Các vùng khác vẽ viền trắng.
  - D-pad di chuyển; giữ R2 + D-pad đổi cỡ; bước tăng tốc 2 → 6 → 24 px khi giữ lâu.
  - L1/R1 đổi vùng; △ thêm (`overlay/add`); □ xoá (`overlay/del`).
  - ✕ lưu: POST `overlay/region` từng vùng, rồi `overlay/edit 0`. ○ huỷ.

**Quy tắc an toàn cho Mono/PUI trong SceShellUI.** Overlay cũ từng sập vì vi phạm các điều này.
- Con trỏ widget giữ trong struct roots **nằm trên stack** của luồng payload (GC quét stack).
- Không tạo đối tượng Mono mỗi nhịp. Mỗi lần dựng chỉ tạo một UIColor cho mỗi màu và một
  chuỗi Name dùng chung. Mỗi nhịp chỉ đặt X/Y/Width/Height (float, không cấp phát).
- Xoá widget bằng phương thức `RemoveFromParent` (0 tham số).
- **Quy tắc an toàn bắt buộc khi gỡ (`POST /api/unload`)**: Luồng `payload_thread_main` sau khi xóa widget khỏi `RootWidget` và xóa trắng các con trỏ stack **bắt buộc phải gọi `mono_thread_detach`** trước khi thoát pthread. Nếu quên `mono_thread_detach`, lần nạp ELF kế tiếp vào cùng PID `SceShellUI` sẽ làm Mono SGen GC (`stop_world`) quét phải pthread đã chết và gây lỗi `CE-108262-9`.

---

## 5.5 Nâng cấp 2026-12-12: Dịch Game Độc Lập 100% Trên PS5 + Tách 2 Tab + Giao Diện `unslop`

- **Chạy độc lập 100% trên PS5 (không cần PC hay app trung gian)**:
  - Nhúng toàn bộ **223 hồ sơ game `ps5tiengviet`** (`catalog_ui.json`, `profiles.tsv`, `terms.tsv` với **3.739 thuật ngữ nhân vật/địa danh**, `common_ui.tsv` với **270 câu menu chung**, tự nhận diện hơn **100 mã `PPSA*` / `CUSA*`**, và **78 nhãn `"· Việt hóa"`**).
  - Gói Việt hóa offline nhị phân phẳng (`.vhbin` magic `PSVHBIN1`): **629.280 câu thoại `grand-theft-auto-vi.vhbin` (54,9 MB)** nạp chỉ trong ~2,2 giây, cộng hỗ trợ tải thêm file `.tsv` của người dùng qua Web (`POST /api/tm/upload_vh`) và tự động lưu cache mọi câu đã dịch online vào `/data/thuyetminh/cache/<game_id>.tsv`.
  - **Port 1:1 thuật toán `FrozenMemory` Compare-Text của Console Translator lên C++20 trên PS5 (`tm_translate.cpp`)**: đầy đủ `Key()` gộp lỗi OCR (`1/l/!/|`, `0/o`, `5/s`, `rn→m`, cắt `Tên:`), `WordsAgree` chặn nhầm tên riêng (`Brian` vs `Bean`), `Opening >= 60%`, `Following >= 75%`, `Near >= 90%`, `Closest Position` và `IsFragment`. Vượt **8/8 bài kiểm tra `TranslationMemoryChecks`** trực tiếp trên PS5 với tốc độ trung bình **`0,071 ms/câu` (`71 µs`)** trên gói 629.280 câu.
- **HTTPS AI Online độc lập bằng Mbed-TLS v2.28.9 tĩnh + AES-NI + Keep-Alive Pool (`tm_translate.cpp`)**:
  - Trên PS5 FW 10.20 (`kstuff`), việc `dlopen` các thư viện hệ thống mới (`libSceHttp.sprx`, `libSceHttp2.sprx`, `libSceLibreSsl3.sprx`) từ tiến trình `elfldr` bị kernel chặn CFI (`SIGKILL`). Do đó `tm_engine.elf` liên kết tĩnh **Mbed-TLS v2.28.9** (`C:\tm_build\mbedtls\build_ps5\libmbedtls_ps5.a`, bật tập lệnh phần cứng `-march=znver2 -maes -mpclmul`) chạy thẳng trên BSD TCP socket + `getaddrinfo`, tương thích mọi firmware PS5 Fat / Slim / Pro.
  - Hỗ trợ **Google Gemini 3.5** (`gemini-3.5-flash-lite` mặc định với `"thinkingLevel": "MINIMAL"`, tự fallback nếu model không hỗ trợ `thinkingConfig` hoặc tự nâng từ `gemini-2.5-*` đã ngừng hoạt động), **Groq Cloud**, **DeepSeek / OpenAI / OpenRouter**, và **Google Free** (không cần key).
  - **Hồ bơi kết nối TLS Keep-Alive + giải mã `Transfer-Encoding: chunked`**: giữ ấm kênh TLS theo từng origin; đo thực tế trên PS5 với hồ sơ God of War (`gow`): câu đầu **`933 ms`** (gồm DNS + TCP + TLS handshake), câu thứ hai giảm còn **`568 ms`** (nhờ tái sử dụng TLS Keep-Alive), và khi gặp lại câu cũ đọc từ cache offline chỉ mất **`0,07 ms`**.
- **Tách riêng 2 tab `Dịch game` (`#translate`) và `Thuyết minh` (`#tm`) + Chế độ Game Đã Sẵn Tiếng Việt `0 ms`**:
  - **Tab `Dịch game` (`#translate`)**: thẻ mã QR ghép nối điện thoại (`http://<ip_ps5>:8386/#translate`, tự hiện trên TV 18 giây khi vào game), 4 bộ đếm `tabular-nums`, kho 223 game `ps5tiengviet` + nút nạp `.tsv`, cấu hình API key AI online, tùy chỉnh phụ đề tiếng Việt trên TV, và bộ kiểm tra dịch / Compare-Text 1:1. Không tải luồng ảnh `/frame.jpg` nên mở trên điện thoại cực nhẹ.
  - **Tab `Thuyết minh` (`#tm`)**: công tắc tiến trình tổng + huy hiệu phần cứng (`PS5 Fat/Slim` / `PS5 Pro`), **3 thẻ Chế độ thuyết minh nhanh** (**`Game đã sẵn tiếng Việt · 0 ms`**, **`Thuyết minh kèm dịch game`**, **`Chỉ hiện phụ đề dịch`**), khung kéo vùng 16:9 `/frame.jpg`, tốc độ đọc và 30 giọng AI.
  - **Đường đi tắt `0 ms` cho game đã sẵn tiếng Việt (`vi_game_mode = true`)**: luồng `watch_thread` bỏ qua hoàn toàn hàng đợi dịch, đẩy thẳng chữ tiếng Việt OCR sang `tm_tts_say` (`0,01 ms`) và tự tắt hộp phụ đề đè trên TV để không che chữ Việt gốc của game.
- **Tối ưu tốc độ cho cả PS5 Fat/Slim và PS5 Pro + Thiết kế lại UI theo `heydamir/unslop`**:
  - `tm_service.cpp` tự nhận diện `PS5 Fat/Slim` (4 luồng ORT, quét 25 Hz) và `PS5 Pro` (5 luồng ORT, quét 30 Hz).
  - `overlay/payload/main.cpp` giảm tần suất gọi `FindContainerSceneByPath("Game")` từ 20 Hz xuống 1 Hz (cắt >90% chi phí `mono_runtime_invoke` lúc chơi game) và dùng nhịp thích ứng (`32 ms` = ~31 FPS khi mở Menu/Chỉnh vùng để tay cầm DualSense phản hồi tức thì; `80 ms` khi đang chơi game).
  - Menu tay cầm trong game (`psvh_cheat_menu.cpp`, giữ `L1+R1`, chuyển 4 tab `● Tổng quan` / `Dịch game` / `Thuyết minh` / `Cheat` bằng `L2/R2`) dùng cây widget cố định (`0,02 ms` ẩn/hiện qua toạ độ `X`, không cấp phát lại đối tượng Mono) và bảng màu **Dark Graphite** của `unslop` (`#141415`, `#0F0F10`, `#232325`, thanh chọn `#E5B84B`, trạng thái bật `#4CC38A`, lưới 4px, chữ hoa đầu câu gọn sạch).

---

## 6. Build

### 6.1 ONNX Runtime 1.32.0 cho PS5

**Thư mục**
- Mã nguồn: `C:\tm_build\ort` (tag v1.32.0); bản sửa lưu ở `tools/ort/ort_ps5.patch`.
- Bản rút gọn đang dùng: `C:\tm_build\ort_min`. Bản đầy đủ cũ: `C:\tm_build\ort_build`.

**Các sửa đổi mã nguồn** (`tools/ort/ort_ps5.patch`)
- `cmake/CMakeLists.txt`: bỏ kiểm tra Iconv khi có `TM_PS5`.
- `EigenNonBlockingThreadPool.h`: `ORT_FALSE_SHARING_BYTES` = 32 khi `__PROSPERO__`,
  vì thread_local không căn được 128.
- `logging.cc`: guard cho PS5.
- `env.cc`: bỏ CPU affinity (không có `cpu_set_t`).
- `utf8_util.h`: tắt static_assert, vì `wchar_t` trên PS5 là 16-bit.

**CMake**
- Generator Ninja, Release, toolchain `cmake/ps5_toolchain.cmake`.
- Cờ trình biên dịch: `-fexceptions -fcxx-exceptions -Wno-deprecated-attributes`.
- `onnxruntime_MINIMAL_BUILD=ON` (chỉ đọc `.ort`), `onnxruntime_REDUCED_OPS_BUILD=ON`,
  `onnxruntime_DISABLE_RTTI=ON`, `onnxruntime_DEV_MODE=OFF`, `FLATBUFFERS_BUILD_FLATC=OFF`.

**Thứ tự build**
- Trước khi configure, chạy `python -E -s tools/ci_build/reduce_op_kernels.py tools/ort/required_operators.config --cmake_build_dir C:\tm_build\ort_min`.
  Dùng `-E -s`, **không** dùng `-I`, vì script cần import module nằm cạnh nó.
- Build thêm `ninja re2` riêng. Nếu thiếu `libre2.a` thì chép từ bản build đầy đủ.
- Bỏ qua lỗi build executable `onnxruntime_mlas_q4dq`.

### 6.2 Engine

```
python -I build.py engine        # ra build/engine/tm_engine.elf (~5.9 MB)
```

- `ORT_BUILD` mặc định là `C:\tm_build\ort_min`.
- Link `--start-group <mọi .a của ORT> --end-group --gc-sections --strip-all`.
- Cờ C++: `-std=gnu++20 -march=znver2`.

### 6.3 Overlay

```
cd overlay
set PATH=C:\Program Files\LLVM\bin;%PATH%
python -I -X utf8 build_overlay.py --src . --out ../build/overlay   # ra psvh_overlay.elf (~1.1 MB)
```

- `build_overlay.py` đã sửa để chỉ thêm `-lm` khi SDK có `libm`.

### 6.4 Đổi model sang .ort

`python -m onnxruntime.tools.convert_onnx_models_to_ort <thư mục> --optimization_style Fixed`.
Đường dẫn phải đặt **trước** các option.

---

## 7. Triển khai

**Bố cục người dùng chép vào PS5** (lấy từ thư mục `release/`):

```
/data/thuyetminh/tm_engine.elf
/data/thuyetminh/models/ocr/det.ort
/data/thuyetminh/models/ocr/rec.ort
/data/thuyetminh/models/ocr/README_MODELS.txt, LICENSE_VieSVTR.txt
(sau này) /data/thuyetminh/models/tts/{text_encoder,duration_predictor,vector_estimator,codec_decoder}.ort
```

Sau đó nạp `psvh_overlay.elf` qua elfldr cổng 9021. Overlay tự lo phần còn lại.

**Gửi ELF từ PC:**

```
python -I -c "import sys; sys.path.insert(0,'.'); import build; from pathlib import Path; build.send(Path('release/psvh_overlay.elf'),'192.168.100.249')"
```

**Đừng bao giờ `curl http://...:9021`.** elfldr sẽ coi request HTTP là một ELF.

**Xem log qua FTP:**
- `ftp://192.168.100.249:2121/data/thuyetminh/boot.txt`
- `ftp://192.168.100.249:2121/data/thuyetminh/engine.log`

---

## 8. Trạng thái (2026-12-09)

### Đã xác minh trên PS5 (hoạt động đầy đủ đầu-cuối)

- **Chụp hình game FULL MÀU HDR 10-bit & SDR 8-bit (`tm_capture.c`)**: tự nhận diện cả SDR 8-bit
  (Y & UV 16×16) và HDR 10-bit (Y 8×8, UV 8×16 12-bit packed, stride `0x660000`, LUT ST 2084
  PQ→sRGB 1024 mục). Web `/frame.jpg` hiển thị **full màu sắc nét**, trong khi OCR đọc thẳng
  luma Y (`det = 16.7 ms` ở 480 px, 4 luồng ORT — tối ưu cho `cpuset 0xea00`).
- **Port 1:1 cơ chế đọc thuyết minh của PC PSTranslate (`PSTranslate.dll`) lên PS5 (`tm_service.cpp` + `tm_tts.cpp`)**:
  - `SamePicture` (`luma > 170`, bước 2×2, ngưỡng `N/2000`, cache 1s): kích OCR ngay lập tức khi có chữ mới (`0 ms` chờ nền), 0% CPU khi phụ đề đứng yên trên nền game 3D đang chuyển động.
  - `LineHygiene` (`LooksHalfDrawn`, `WithoutStray`, `LooksLikeSign`): tự bỏ nhãn HUD in hoa ngắn (`NGỒI`, `MỞ`, ký tự rác) và bỏ tối đa 5 khung fade-in.
  - `SubtitleStabilityTracker`: **`AcceptAtOnce`** (`0 ms` trễ ổn định cho câu hoàn chỉnh `conf >= 0.90`, `>= 3` từ, kết thúc `.!?…`), `Grows` chống đọc sớm kiểu đánh máy, **`FastAcceptDisplaced`** chống bỏ sót dòng phụ đề biến mất nhanh, bộ nhớ 8 dòng gần nhất (3s).
  - `RollingSubtitleMemory` (16 dòng / 30s, Dice bigram `>= 0.75`): tự cắt phần chữ đã đọc khi khung phụ đề 2 dòng cuộn lên.
  - `OcrFuzzyDeduplicator` + bộ lọc trùng 10s (gộp dấu tiếng Việt và `1/l/i/!/|`, `0/o`, `u/v`): chống đọc lặp tuyệt đối.
- **Động cơ TTS 3 tầng không trễ (đã gỡ bỏ VieNeu Nano nặng 260 MB)**: **Kokoro-Vi-Lite (2 giọng) + Trà Đá 10M (11 giọng gồm 3 giọng Miền Nam) + Piper VITS (6 giọng gồm Yến Nhi Miền Nam)** (`tm_tts.cpp` + cầu âm thanh `SceShellUI`):
  - **2 giọng Kokoro-Vietnamese-Lite (`kokoro_vi_lite.ort` 12,76 MB, Apache-2.0)**: **`Diễm Trinh`** (nữ Bắc) và **`Đức Duy`** (nam Bắc) ở **24 kHz**. Đo live trên PS5: **`130–402 ms`** (`RTF = 0,073×`), 1 pass liền mạch, `0,00s` ngắt ở dấu `.`.
  - **11 giọng Trà Đá TTS 10M (`trada_{enc,cfm2,dec}.ort` 38,2 MB, CC BY-NC-SA 4.0 từ `tsdocode/trada-tts`)**: kiến trúc 2 bước IntMeanFlow 24 kHz + ISTFT 1920 điểm hỗn hợp 15×128 C++. Bao gồm **3 giọng Miền Nam** (`Minh Nam`, `Ái Hân`, `Yến Nhi`) và **8 giọng phong cách** (`Game · Nam`, `Review Phim`, `Kể Chuyện`, `Bản Tin`...). Đo live trên PS5 đang chạy game HDR: **`120–139 ms`** cho câu 16–21 từ (`2,58–2,86s` thoại, **`RTF = 0,046×`** — nhanh hơn **21×** thời gian thực!).
  - **6 giọng Piper VITS (`piper_csa.ort` 77,8 MB, MIT)**: `Hạt Dẻ`, `Quang Huy`, `Đại Hải`, `Ly Ly`, `Thu Hà`, `Yến Nhi (Miền Nam)`.
- **Giao diện Web & TV thiết kế lại theo phong cách Overdrive OLED Dark (`https://github.com/MyLuxy/overdrive`)**:
  - Nền đen OLED `#000000`, thẻ `#111114` viền mảnh, nút chính trắng sắc nét `#f5f5f7`, thanh tab dạng viên thuốc.
  - **Tab lọc theo từng Model đọc** (`Tất cả` · `Kokoro 24kHz` · `Trà Đá 24kHz` · `Piper VITS` · `Giọng Miền Nam`).
  - **Công tắc Bật/Tắt chế độ Thuyết minh (`/api/tm/service`)** đồng bộ giữa tab Tổng quan, tab Thuyết minh và menu TV — tắt sẽ đóng hẳn `tm_engine.elf` (0% CPU/RAM).
  - **1 payload duy nhất (`psvh_overlay.elf`)**: tự động nạp `/data/thuyetminh/tm_engine.elf` qua `127.0.0.1:9021` (khi chế độ Thuyết minh đang bật), không cần chạy 2 payload.
  - **Menu tay cầm chuyển ra tab Tổng quan & Hub TV (`psvh_cheat_menu.cpp` + `psvh_tm_overlay.cpp`)**: giữ tổ hợp trên tay cầm mở **Hub 3 mục** (`Cheat` · `Cài đặt Thuyết minh` · `Chỉnh vùng trên TV`), tự khóa focus tay cầm vào `SceShellUI` (`scePadSetProcessFocus`) để không di chuyển nhân vật game khi chỉnh, và sửa biểu tượng nút lưu `[?]` thành `×` (U+00D7).
- **Gom 1 cổng duy nhất `8386` & đóng dịch vụ sạch**: `web_server.cpp` proxy `/api/tm/*` và
  `/frame.jpg` sang `127.0.0.1:8390`, có nút **Đóng dịch vụ** (`POST /api/tm/quit` gọi `_exit(0)`
  ngay) và tự tắt engine khi gỡ overlay.
- **Bỏ tên người nói (`skip_speaker`)**: công tắc "Không đọc tên người nói (`Tên: phụ đề`)" bật mặc
  định, tự cắt tiền tố `Halifax: ` trước khi đọc.
- **1 tile duy nhất**: bỏ tile phụ `FAKE08390`, giữ duy nhất `FAKE08585` dùng logo gốc
  `assets/psvh_logo.png` với tên **`PSVIETHOA OVERLAYS 2.0`**.

---

## 9. Sự cố đã gặp và bài học

- **PS5 sập hẳn khi nhận `tm_ocrtest.elf` 23 MB**, trước `main`: file `ocrtest.txt` không được tạo.
  Cách xử lý là build ORT rút gọn, strip, và thêm boot marker. Bản 5,9 MB chạy ổn.
  **Trước khi gửi ELF nặng mới phải báo người dùng.**
- **Lỗi build ORT và cách sửa**
  - Không tìm thấy Iconv: bỏ qua bằng `TM_PS5`.
  - `-Werror=deprecated-attributes` (abseil): `-Wno-deprecated-attributes`.
  - "throw with exceptions disabled": `-fexceptions -fcxx-exceptions`.
  - Căn lề thread_local 128: đặt 32.
  - Không link được flatc: `FLATBUFFERS_BUILD_FLATC=OFF`.
  - Thiếu `logging.h` / `cpu_set_t` / static_assert `wchar_t`: guard bằng `__PROSPERO__`.
  - Thiếu `re2` khi link: `ninja re2`.
- **Python và công cụ**
  - Chạy với `python -I` thì không thấy gói trong user site-packages (onnx).
  - Console Windows cp1252 làm hỏng chữ Việt: `sys.stdout.reconfigure(encoding="utf-8")`.
- **PS5 hiện chữ Việt trong JSON bị vỡ** khi đọc bằng Python trên PC: đọc bằng
  `sys.stdin.buffer.read().decode('utf-8')`.
- **Tay cầm:** `psvh_pad_poll` trả về cạnh nhấn (`pressed`). Hai module cùng đọc trong một nhịp
  thì module thứ hai mất cạnh nhấn, nên đã thêm cache 25 ms.

---

## 10. Giấy phép

| Thành phần | Giấy phép |
|---|---|
| Mã dự án (engine, phần thêm vào overlay) | GPL-3.0-or-later |
| Overlay gốc smoxa/ps5-new-overlay | GPL-3.0 |
| ONNX Runtime | MIT |
| PP-OCRv5 det | Apache-2.0 |
| VieSVTR rec | **CC BY-NC 4.0** (chỉ phi thương mại, phải ghi công) |
| Kokoro-Vietnamese-Lite (`loanhviet/Kokoro-Vietnamese-Lite`, distilled from `contextboxai/Kokoro-Vietnamese`) | Apache-2.0 |
| Trà Đá TTS 10M (`tsdocode/trada-tts`) | **CC BY-NC-SA 4.0** (phi thương mại, phải ghi công) |
| Piper VITS Vietnamese (`CakeByVPBank/piper-pgl-v4-vi_VN-version39_epoch39`) | MIT |
| Mbed-TLS v2.28.9 (`Mbed-TLS/mbedtls`) | Apache-2.0 OR GPL-2.0-or-later |
| Hệ thống thiết kế UI `unslop` (`heydamir/unslop`, Damir Sokolovsky) | CC BY 4.0 |
| stb_image_write | Public domain / MIT |
