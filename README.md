# PSVietHoa Overlays Plus (`v1.0.0-beta` — Public Beta Test)

> **[BETA TEST]** Phiên bản hiện đang trong giai đoạn **Beta Test** thử nghiệm cộng đồng.
> **Đã kiểm thử & xác nhận hoạt động ổn định thực tế trên máy `PS5 Pro — Firmware 10.20`** (hỗ trợ đầy đủ **PS5 Fat · PS5 Slim · PS5 Pro** chạy Jailbreak `elfldr` + `kstuff`).

**Tiện ích All-in-One chạy độc lập 100% trực tiếp trên PlayStation 5 Jailbreak:**
**Dịch Game Việt Hóa Offline & AI Online thời gian thực trên màn hình TV** · **Thuyết Minh 30 Giọng Đọc AI Tiếng Việt 24kHz** · **Chế Độ Thuyết Minh 0 ms Cho Game Đã Sẵn Tiếng Việt** · **OSD Hiệu Năng & Điều Khiển Quạt** · **Cheat Hub & Chặn DNS Cập Nhật Sony**.

> **Không cần mở PC đi kèm · Không cần Capture Card · Không cần Remote Play · Không cần `etaHEN`.**
> Mọi quá trình chụp khung hình HDR/SDR, nhận dạng chữ (OCR), so khớp bộ câu Việt hóa (`Compare-Text 1:1`), gọi HTTPS AI trực tiếp từ PS5, dựng phụ đề tiếng Việt lên TV và phát giọng đọc qua HDMI/tai nghe đều diễn ra **ngay bên trong máy PS5**. Điện thoại chỉ dùng để quét mã QR mở trang cài đặt nhanh qua Wi-Fi nội bộ (`http://<IP-PS5>:8386`).

---

## Mục lục
1. [Tính năng nổi bật của bản `v1.0.0-beta`](#1-tính-năng-nổi-bật-của-bản-v100-beta)
2. [Danh sách 14 bộ Việt hóa Offline đi kèm sẵn (916.629 câu)](#2-danh-sách-14-bộ-việt-hóa-offline-đi-kèm-sẵn-916629-câu)
3. [Yêu cầu hệ thống](#3-yêu-cầu-hệ-thống)
4. [Hướng dẫn cài đặt chi tiết từ A–Z](#4-hướng-dẫn-cài-đặt-chi-tiết-từ-az)
5. [Hướng dẫn sử dụng trên Điện thoại / Web (`:8386`)](#5-hướng-dẫn-sử-dụng-trên-điện-thoại--web-8386)
6. [Hướng dẫn điều khiển bằng Tay cầm DualSense trong Game](#6-hướng-dẫn-điều-khiển-bằng-tay-cầm-dualsense-trong-game)
7. [Cách tự nạp thêm gói Việt hóa `.tsv` cho game mới](#7-cách-tự-nạp-thêm-gói-việt-hóa-tsv-cho-game-mới)
8. [Câu hỏi thường gặp & Xử lý sự cố (Troubleshooting)](#8-câu-hỏi-thường-gặp--xử-lý-sự-cố-troubleshooting)
9. [Hướng dẫn tự biên dịch từ mã nguồn (Build from Source)](#9-hướng-dẫn-tự-biên-dịch-từ-mã-nguồn-build-from-source)
10. [Giấy phép & Ghi công (Licenses & Credits)](#10-giấy-phép--ghi-công-licenses--credits)

---

## 1. Tính năng nổi bật của bản `v1.0.0-beta`

### Dịch Game Hybrid 3 Tầng (Tự động nhận diện `PPSA*` / `CUSA*`)
- **Tầng 1 — Bộ câu Việt hóa Offline (`Compare-Text 1:1 FrozenMemory`, `< 0.05 ms`)**:
  - Tích hợp thuật toán so khớp mờ chống lỗi OCR 1:1: tự gộp ký tự nhầm (`1/l/!/|`, `0/o`, `5/s`, `rn → m`, ký tự Bắc Âu `þ → p`, `ð → d`, `ø → o`), bắt sớm câu đang hiện dần (`Opening >= 60%`), bám mạch thoại kế tiếp (`Following >= 75%`), so khớp câu dài lỗi chữ (`Near >= 90%`) và chặn đoán nhầm tên riêng (`WordsAgree`).
  - Tra cứu gói 629.280 câu trực tiếp trên CPU PS5 chỉ mất trung bình **`0.055 ms/câu`**.
- **Tầng 2 — Bộ nhớ đệm Cache Offline tự động (`/data/thuyetminh/cache/<game_id>.tsv`, `< 0.1 ms`)**:
  - Mọi câu thoại được dịch qua AI Online đều tự động lưu vĩnh viễn vào ổ cứng PS5 theo từng game — gặp lại lần sau hiển thị tức thì không tốn lượt gọi API.
- **Tầng 3 — Dịch AI Online qua HTTPS độc lập trên PS5 (`Mbed-TLS AES-NI + TLS Keep-Alive`)**:
  - Tích hợp sẵn **224 hồ sơ game `ps5tiengviet`** cùng **3.739 thuật ngữ nhân vật, địa danh, quan hệ xưng hô** (ví dụ Kratos – Atreus xưng *Ta – con*, Mimir gọi *người anh em*...).
  - Hỗ trợ **Google Gemini 3.5** (`gemini-3.5-flash-lite` / `3.5-flash` / `3.8-flash`), **Groq Cloud** (`llama-3.3-70b-versatile`), **DeepSeek / OpenAI / OpenRouter** (chuẩn `/v1/chat/completions`), và **Google Free** (dịch miễn phí ngay cả khi chưa nhập API key).
  - Giữ ấm đường truyền **TLS Keep-Alive** giúp giảm ~350 ms độ trễ mạng từ câu thoại thứ hai trở đi (~500–570 ms/câu).
- **Khung phụ đề tiếng Việt trên TV tinh chỉnh gọn sạch**:
  - Hộp nền phụ đề tự tính bề rộng ký tự tiếng Việt để **ôm sát vừa khít dòng chữ Việt hóa** (không che thừa khung hình game), hỗ trợ cả chế độ **Đè trực tiếp tâm dòng chữ gốc** lẫn **Thanh phụ đề đáy màn hình**.

### Tách riêng Tab `Thuyết minh` & Chế độ `0 ms` cho Game Đã Sẵn Tiếng Việt
- **30 giọng đọc AI tiếng Việt 24kHz chạy offline ngay trên PS5**:
  - **Kokoro-Vi-Lite (2 giọng)**: *Diễm Trinh*, *Đức Duy*.
  - **Trà Đá 10M siêu tốc (11 giọng, RTF ~0.046× — nhanh gấp 21× thời gian thực)**: có đủ **3 giọng Miền Nam** (*Minh Nam*, *Ái Hân*, *Yến Nhi*) và các phong cách *Game · Nam*, *Review Phim*, *Kể Chuyện*, *Bản Tin*...
  - **Piper VITS (6 giọng)** & **VieNeu Stream (11 giọng)**.
  - Cầu âm thanh `SceShellUI` phát giọng đọc trực tiếp qua HDMI TV hoặc tai nghe cắm tay cầm DualSense mà không làm ngắt tiếng game.
- **Chế độ riêng cho Game Đã Sẵn Tiếng Việt (`0 ms`)**:
  - Chỉ 1 chạm bật **`Game đã sẵn tiếng Việt`**: hệ thống bỏ qua hoàn toàn bước dịch, đẩy thẳng chữ tiếng Việt OCR trên màn hình sang bộ đọc giọng nói và tự ẩn hộp phụ đề đè trên TV.

### Tối ưu riêng cho PS5 Fat / Slim & PS5 Pro + Giao diện Dark Graphite (`unslop`)
- Tự động nhận diện phần cứng **PS5 Fat/Slim** (4 luồng ORT, quét 25 Hz) và **PS5 Pro** (5 luồng ORT, quét 30 Hz).
- Nhịp quét `SceShellUI` thích ứng (`32 ms` = ~31 FPS khi mở Menu tay cầm giúp điều hướng mượt tức thì; hạ xuống `80 ms` và dò scene 1 Hz khi đang chơi game để giảm >90% tải nền).
- Đi kèm đầy đủ **OSD theo dõi FPS / Nhiệt độ CPU-GPU-SSD / RAM-VRAM / Công suất**, **Điều khiển quạt làm mát**, **Cheat trong game (`.json` / `.shn` / `.mc4`)**, và **Máy chủ chặn DNS cập nhật Sony (`127.0.0.1`)**.

---

## 2. Danh sách 14 bộ Việt hóa Offline đi kèm sẵn (916.629 câu)

Bản phát hành **`Full`** trong mục **Releases** đã đóng gói sẵn 14 bộ dữ liệu nhị phân phẳng (`.vhbin`) nạp siêu tốc trên PS5 cùng 270 câu giao diện/menu chung:

| # | Tên Game | Mã Hồ Sơ (`.vhbin`) | Số câu Việt hóa | Tự nhận Mã Đĩa tiêu biểu |
|---|---|---|---:|---|
| 1 | **Grand Theft Auto VI** | `grand-theft-auto-vi` | **629.280** | `PPSA38500`, `PPSA01547` |
| 2 | **Call of Duty: Modern Warfare 4** | `cod-mw4` | **43.380** | Chọn trong danh sách / Auto |
| 3 | **Marvel's Spider-Man Remastered** | `spider-man-remastered` | **42.777** | `PPSA01411`, `PPSA01412`, `CUSA02299` |
| 4 | **God of War / God of War Ragnarök** | `gow` | **41.739** | `PPSA08329`, `PPSA08330`, `PPSA08331`, `CUSA34384` |
| 5 | **Marvel's Wolverine** | `marvels-wolverine` | **38.131** | `PPSA03671`, `PPSA03672` |
| 6 | **Marvel's Spider-Man: Miles Morales** | `spider-man-miles-morales` | **21.985** | `PPSA01416`, `PPSA01417`, `CUSA17722` |
| 7 | **Dying Light: The Beast** | `dying-light-the-beast` | **21.715** | `PPSA24190`, `PPSA24191` |
| 8 | **Far Cry 4** | `far-cry-4` | **17.236** | `CUSA00496`, `CUSA00462` |
| 9 | **Far Cry 3 Classic Edition** | `far-cry-3` | **14.794** | `CUSA10357`, `CUSA10326` |
| 10 | **Stellar Blade** | `stellarblade` | **12.303** | `PPSA13196`, `PPSA13197`, `PPSA13198` |
| 11 | **Split Fiction** | `split-fiction` | **11.160** | `PPSA25352`, `PPSA25353` |
| 12 | **Onimusha: Way of the Sword** | `onimusha-way-of-the-sword` | **8.885** | Chọn trong danh sách / Auto |
| 13 | **It Takes Two** | `it-takes-two` | **8.145** | `PPSA02342`, `PPSA02343`, `CUSA16746` |
| 14 | **Alan Wake Remastered** | `alan-wake-remastered` | **5.099** | `PPSA01924`, `PPSA01925`, `CUSA26513` |

*(Ngoài 14 bộ câu đầy đủ trên, 210 game còn lại trong danh sách 224 game đều có sẵn hồ sơ ngữ cảnh + từ điển nhân vật để kết hợp cùng Gemini / Groq / DeepSeek / Google Free dịch chuẩn xưng hô và tự động lưu cache offline).*

---

## 3. Yêu cầu hệ thống

- **Máy PS5 (Fat / Slim / Pro)** đã kích hoạt Jailbreak với **`elfldr` (mặc định cổng `9021`)** và **`kstuff`**.
- **FTP payload** (mặc định cổng `2121`) để chép thư mục `thuyetminh` vào `/data/` trong lần cài đầu tiên.
- **Điện thoại hoặc máy tính** kết nối cùng mạng Wi-Fi / LAN với PS5 (nếu dùng dịch AI Online thì mạng Wi-Fi của PS5 cần có kết nối Internet; lưu ý tắt chặn DNS hoặc không chặn `googleapis.com` / `api.groq.com`).

---

## 4. Hướng dẫn cài đặt chi tiết từ A–Z

### Bước 1 — Tải gói phát hành
Vào mục [**Releases**](https://github.com/thanhsondev/psviethoa-overlays-plus/releases) tải một trong các gói sau:
- **`PSVietHoa-Overlays-Plus-v1.0.0-beta-Full.zip`** *(Khuyên dùng cho lần cài đầu tiên)*: Đầy đủ `psvh_overlay.elf` + `tm_engine.elf` + toàn bộ model OCR & 30 giọng đọc AI + 14 bộ Việt hóa `.vhbin`.
- **`PSVietHoa-Overlays-Plus-v1.0.0-beta-Update-NoModels.zip`** *(Dành cho người cập nhật)*: Gồm `psvh_overlay.elf` + `tm_engine.elf` + 224 hồ sơ & 14 bộ `.vhbin` (bỏ qua thư mục `models/` nặng nếu máy bạn đã chép từ trước).

### Bước 2 — Chép thư mục `thuyetminh` vào `/data/` trên PS5 (Chỉ làm 1 lần)
1. Giải nén file `.zip` vừa tải trên máy tính hoặc điện thoại.
2. Mở phần mềm **FileZilla** hoặc **WinSCP**, kết nối FTP tới địa chỉ IP của PS5 (cổng `2121`, chế độ Anonymous, lưu ý để **Transfer Type = Binary / Nhị phân**).
3. Chép nguyên thư mục **`thuyetminh`** vào bên trong thư mục **`/data/`** của PS5 sao cho đường dẫn trên PS5 khớp chính xác như sau:
   ```text
   /data/thuyetminh/
   ├── tm_engine.elf
   ├── models/
   │   ├── ocr/
   │   │   ├── det.ort
   │   │   └── rec.ort
   │   └── tts/
   │       ├── kokoro_vi_lite.ort, kokoro_vi_g2p.tsv, kokoro_vocab.txt
   │       ├── trada_enc.ort, trada_cfm2.ort, trada_dec.ort, trada_voices.bin
   │       ├── piper_csa.ort, piper_tokens.txt, vi_piper_g2p.tsv
   │       └── text_encoder.ort, duration_predictor.ort, vector_estimator.ort, codec_decoder.ort, voices_v3_nano.bin, vi_g2p.tsv
   └── viethoa/
       ├── catalog_ui.json, profiles.tsv, terms.tsv, common_ui.tsv
       └── gow.vhbin, grand-theft-auto-vi.vhbin, spider-man-remastered.vhbin, ... (14 gói .vhbin)
   ```

### Bước 3 — Gửi `psvh_overlay.elf` vào cổng `9021` (`elfldr`)
Mỗi lần bật máy PS5 và kích hoạt Jailbreak xong, bạn **chỉ cần gửi duy nhất 1 file `psvh_overlay.elf`** tới cổng `9021` (Overlay sẽ tự động nạp ngầm `/data/thuyetminh/tm_engine.elf` cho bạn):

- **Cách 1 (App gửi Payload)**: Dùng *NetCat GUI*, *PS5 Payload Sender* (Android/iOS) chọn file `psvh_overlay.elf` → gửi tới `<IP_PS5>` cổng `9021`.
- **Cách 2 (Lệnh PowerShell 1 dòng trên Windows — thay `192.168.1.100` bằng IP PS5)**:
  ```powershell
  $c = New-Object Net.Sockets.TcpClient("192.168.1.100", 9021); $b = [IO.File]::ReadAllBytes(".\psvh_overlay.elf"); $c.GetStream().Write($b, 0, $b.Length); $c.Close()
  ```

### Bước 4 — Quét mã QR trên màn hình TV
- PS5 hiện thông báo *PSVIETHOA OVERLAYS 2.0 + Dịch Game Online/Offline đang chạy*.
- Mở một tựa game bất kỳ: góc trên bên phải màn hình TV sẽ hiện **Thẻ Mã QR** trong 24 giây (bấm `○` trên tay cầm nếu muốn đóng sớm).
- Đưa camera điện thoại quét mã QR (hoặc mở trình duyệt truy cập `http://<IP_PS5>:8386/#translate`) để bắt đầu điều khiển.

---

## 5. Hướng dẫn sử dụng trên Điện thoại / Web (`:8386`)

### 5.1 Tab `Dịch game` (`#translate`)
1. **Chọn hồ sơ game (`224 game`)**:
   - Để mặc định **`Tự động theo mã đĩa (PPSA / CUSA)`**: hệ thống tự nhận diện game đang chạy trên PS5 để nạp gói `.vhbin` và từ điển nhân vật tương ứng.
   - Với game chưa có mã đĩa tự động, gõ tên game vào ô tìm kiếm và bấm **`Chọn game`**.
2. **Chọn chế độ dịch & nhập API Key AI Online**:
   - **`Việt hóa + AI online` *(Khuyên dùng)***: Ưu tiên tra bộ câu Việt hóa offline (`0.05 ms`) → tra cache đã dịch (`0.1 ms`) → câu nào mới chưa có mới gọi AI Online rồi tự lưu vào cache.
   - **`Chỉ Việt hóa offline`**: Chỉ dùng gói `.vhbin` / `.tsv` trên máy, không gọi mạng.
   - **Đặt API Key**: Dán khóa **Google Gemini** (khuyên dùng model `gemini-3.5-flash-lite` cho tốc độ ~500 ms và hiểu sâu ngữ cảnh xưng hô), **Groq Cloud**, hoặc **DeepSeek / OpenAI / OpenRouter** rồi bấm **`Lưu cấu hình dịch & API key`**. Nếu chưa có key, chọn **`Google Free`** để dịch miễn phí ngay lập tức.
3. **Chỉnh phụ đề tiếng Việt trên TV**:
   - Bật **`Hiện phụ đề tiếng Việt trực tiếp trên màn hình TV`**.
   - **`Đè trực tiếp lên hộp chữ gốc của game`**: Hộp nền đen sẽ ôm vừa khít chữ Việt hóa và đặt ngay đúng toạ độ dòng phụ đề mà OCR phát hiện. Tắt công tắc này nếu bạn muốn phụ đề luôn nằm cố định ở thanh đáy màn hình (tuỳ chỉnh toạ độ dọc `Y`).
   - Tuỳ chỉnh **Cỡ chữ (`20–54 px`)**, **Độ đậm nền (`0–100%`)**, **Màu chữ** và công tắc **Hiện kèm câu gốc phía trên**.

### 5.2 Tab `Thuyết minh` (`#tm`)
1. **Chọn nhanh 1 trong 3 Chế độ**:
   - **`Game đã sẵn tiếng Việt · 0 ms`**: Dùng khi chơi các bản game đã cài PKG Việt hóa sẵn — đọc thẳng chữ tiếng Việt trên màn hình thành giọng nói, tự tắt hộp phụ đề đè trên TV.
   - **`Thuyết minh kèm dịch game`**: Dịch phụ đề tiếng Anh/ngoại ngữ sang tiếng Việt rồi vừa hiện chữ lên TV vừa đọc giọng nói.
   - **`Chỉ hiện phụ đề dịch`**: Chỉ đọc phụ đề tiếng Việt bằng mắt trên TV, tắt giọng đọc.
2. **Căn khung `Vùng đọc chữ trên màn hình` & Bật quét tự động**:
   - Khi đang ở trong game (lưu ý: màn hình Home chính của PS5 không xuất luồng video game nên cần mở vào trong game), khung 16:9 sẽ hiện ảnh game thực tế.
   - Kéo khung xanh bao trùm khu vực game hiển thị phụ đề → bấm **`Lưu vùng`**.
   - Bật công tắc **`Quét và nhận dạng chữ trên màn hình tự động`** trong mục *Nhận dạng & tốc độ đọc*.
3. **Chọn giọng đọc & tốc độ**:
   - Chọn 1 trong **30 giọng đọc AI** (gợi ý: dòng **Trà Đá 24kHz** cho tốc độ phản hồi cực nhanh `~70–140 ms`, có sẵn 3 giọng Miền Nam *Minh Nam*, *Ái Hân*, *Yến Nhi*; dòng **Kokoro 24kHz** *Diễm Trinh*, *Đức Duy* cho chất giọng truyền cảm).
   - Bật **`Không đọc tên nhân vật ở đầu câu`** để bỏ qua phần `KRATOS:` / `ATREUS:` khi phát giọng.

### 5.3 Các Tab tiện ích khác
- **`Bố cục OSD` & `Hiệu năng`**: Bật/tắt thanh chỉ số FPS, nhiệt độ CPU/GPU/M.2 SSD, xung nhịp, điện năng tiêu thụ và chỉnh mục tiêu nhiệt độ quạt làm mát PS5.
- **`Cheat`**: Tự nạp file cheat trong `/data/PSVIETHOA/cheats/` (hoặc `/data/etaHEN/cheats/`) theo đúng mã đĩa & phiên bản game đang chạy.
- **`Chặn DNS`**: Máy chủ DNS nội bộ tại `127.0.0.1` chặn máy chủ cập nhật firmware & telemetry của Sony (vẫn cho phép tên miền API dịch AI đi qua bình thường).
- **`Hệ thống`**: Đổi ngôn ngữ giao diện và nút **`Gỡ khỏi SceShellUI`** giúp gỡ sạch overlay để nạp bản ELF mới mà không cần khởi động lại PS5.

---

## 6. Hướng dẫn điều khiển bằng Tay cầm DualSense trong Game

Không cần cầm điện thoại khi đang chơi — mọi tính năng cốt lõi đều điều khiển được ngay trên màn hình TV:

| Thao tác tay cầm | Chức năng |
|---|---|
| **Giữ `L1 + R1` (~0.6 giây)** | Mở / Đóng Menu **PSVietHoa Overlays** trong game *(tự khóa input không làm trôi nhân vật)* |
| **`L2` / `R2`** | Chuyển nhanh giữa các tab: **`Tổng quan`** · **`Dịch game`** · **`Thuyết minh`** · **`Cheat`** |
| **`D-Pad Lên / Xuống`** | Di chuyển qua từng dòng cài đặt |
| **`×` hoặc `D-Pad Trái / Phải`** | Bật/tắt phụ đề, đổi chế độ dịch, bật **`Hiện viền khung vùng đọc trên màn hình TV`**, đổi cỡ chữ, tốc độ đọc, bật mã cheat |
| **`○`** | Quay về tab Tổng quan hoặc đóng Menu *(cũng dùng để tắt nhanh bảng Mã QR lúc mới vào game)* |
| **Giữ `L3 + R3` (~1 giây)** *(hoặc chọn `Chỉnh khung vùng đọc chữ` trong Menu)* | Mở **Trình chỉnh khung vùng đọc trực tiếp trên TV**:<br>• `D-Pad`: Di chuyển khung vùng đọc<br>• Giữ `R2 + D-Pad`: Phóng to / thu nhỏ khung<br>• `L1 / R1`: Chuyển vùng đọc · `△`: Thêm vùng · `□`: Xoá vùng<br>• `×`: Lưu vùng · `○`: Huỷ thay đổi |

---

## 7. Cách tự nạp thêm gói Việt hóa `.tsv` cho game mới

Bạn có thể tự bổ sung gói câu Việt hóa cho bất kỳ tựa game nào trong danh sách 224 game:
1. Chuẩn bị một file văn bản UTF-8 đuôi **`.tsv`**, mỗi dòng gồm câu tiếng Anh gốc và câu tiếng Việt ngăn cách bởi ký tự **TAB** (`\t`):
   ```tsv
   Press X to continue	Nhấn X để tiếp tục
   Boy, stay close to me.	Con trai, đi sát vào ta.
   ```
2. Mở tab **`Dịch game`** trên điện thoại/máy tính → chọn tựa game muốn nạp → bấm nút **`Tải file .tsv`** và chọn file vừa tạo.
3. File sẽ được lưu trực tiếp vào `/data/thuyetminh/viethoa/<game_id>.tsv` trên PS5 và kích hoạt thuật toán `Compare-Text 1:1` ngay lập tức.

---

## 8. Câu hỏi thường gặp & Xử lý sự cố (Troubleshooting)

- **Khung xem trước vùng đọc báo *"không thấy bộ đệm khung hình"*?**
  → Màn hình chính (Home Screen) của PS5 không khởi tạo bộ đệm ghi hình game. Bạn chỉ cần **mở vào bên trong một tựa game** là ảnh 16:9 full màu sẽ xuất hiện ngay.
- **Đã vào game nhưng chưa thấy dịch hoặc đọc phụ đề?**
  → Kiểm tra ở tab **`Thuyết minh`** xem công tắc **`Quét và nhận dạng chữ trên màn hình tự động`** đã bật chưa, và bật thử **`Hiện viền khung vùng đọc trên màn hình TV`** trong Menu `L1 + R1` để chắc chắn khung vùng đọc đang bao quanh đúng chỗ chữ phụ đề của game.
- **Dùng Chặn DNS `127.0.0.1` của Overlay thì lưu ý gì?**
  → Danh sách chặn mặc định chỉ chặn máy chủ Sony nên Gemini / Groq / Google Free vẫn dịch bình thường. Tuy nhiên khi vừa khởi động lại PS5 mà **chưa gửi `psvh_overlay.elf`**, máy chủ DNS `127.0.0.1` chưa chạy nên PS5 sẽ tạm không phân giải được tên miền cho tới khi bạn nạp payload (hoặc đổi DNS mạng PS5 về Tự động khi không dùng).
- **Không muốn dùng dịch/thuyết minh khi chơi game đối kháng để tiết kiệm tối đa tài nguyên?**
  → Tắt công tắc tổng ở đầu tab **`Thuyết minh`** (hoặc dòng *Tiến trình engine* trong Menu `L1 + R1`): tiến trình `tm_engine.elf` sẽ đóng hoàn toàn, trả lại **100% CPU & RAM** cho game trong khi OSD FPS/Nhiệt độ và Cheat vẫn hoạt động bình thường.

---

## 9. Hướng dẫn tự biên dịch từ mã nguồn (Build from Source)

Dự án biên dịch trực tiếp trên Windows bằng **LLVM/Clang** nhắm tới target `x86_64-sie-ps5` và **ps5-payload-sdk** (không cần WSL):

```powershell
# 1. Biên dịch Overlay + Loader + Web UI (ra build/overlay/psvh_overlay.elf)
python -I -X utf8 overlay\build_overlay.py

# 2. Biên dịch Engine OCR + Compare-Text + Mbed-TLS HTTPS + TTS (ra build/engine/tm_engine.elf)
#    Yêu cầu thư viện tĩnh ONNX Runtime rút gọn tại C:\tm_build\ort_min và Mbed-TLS tại C:\tm_build\mbedtls
python -I -X utf8 build.py engine
```

Chi tiết kỹ thuật sâu về kiến trúc bộ nhớ `SceAvCapture` HDR 10-bit/SDR, cấu hình cross-compile ONNX Runtime 1.32.0, Mbed-TLS AES-NI và quy tắc an toàn Mono SGen GC trong `SceShellUI` được ghi chép đầy đủ tại [`GHI_CHEP_TIEN_DO.md`](GHI_CHEP_TIEN_DO.md).

---

## 10. Giấy phép & Ghi công (Licenses & Credits)

Dự án là phần mềm mã nguồn mở **phi thương mại**, phát hành theo giấy phép **GPL-3.0-or-later**. Khi phân phối lại các gói kèm mô hình OCR/TTS, vui lòng giữ nguyên tệp giấy phép trong thư mục `models/`:

| Thành phần | Giấy phép | Ghi công |
|---|---|---|
| **PSVietHoa Overlays Plus** (`overlay/`, `build.py`, `tools/`) | **GPL-3.0-or-later** | PSVietHoa Team |
| Overlay nền tảng gốc & SDK | **GPL-3.0** | `smoxa/ps5-new-overlay`, John Törnblom (`ps5-payload-sdk`) |
| ONNX Runtime v1.32.0 | **MIT** | Microsoft |
| PP-OCRv5 Mobile Detection | **Apache-2.0** | PaddleOCR |
| VieSVTR v7 Vietnamese OCR | **CC BY-NC 4.0** *(Phi thương mại)* | Xem `release/thuyetminh/models/ocr/LICENSE_VieSVTR.txt` |
| Kokoro-Vietnamese-Lite 24kHz | **Apache-2.0** | `loanhviet/Kokoro-Vietnamese-Lite` |
| Trà Đá TTS 10M 24kHz | **CC BY-NC-SA 4.0** *(Phi thương mại)* | `tsdocode/trada-tts` |
| Piper VITS Vietnamese | **MIT** | `CakeByVPBank/piper-pgl-v4-vi_VN-version39_epoch39` |
| Mbed-TLS v2.28.9 | **Apache-2.0 / GPL-2.0+** | Arm / TrustedFirmware |
| Hệ thống thiết kế giao diện `unslop` | **CC BY 4.0** | Damir Sokolovsky (`heydamir/unslop`) |
