# HƯỚNG DẪN CHI TIẾT CÁC TÍNH NĂNG
# PSVietHoa Overlays Plus (Phiên bản thử nghiệm v1.0.0-beta)

> **Đối tượng đọc:** Người dùng PlayStation 5, không cần biết lập trình.
> **Mục tiêu:** Giúp bạn hiểu rõ tool này làm gì, có những tính năng gì và cách dùng từng bước.

---

## Mục lục

1. [Tool này là gì?](#1-tool-này-là-gì)
2. [Tóm tắt 6 nhóm tính năng chính](#2-tóm-tät-6-nhóm-tính-năng-chính)
3. [Chi tiết từng tính năng](#3-chi-tiết-từng-tính-năng)
4. [Cách cài đặt từ A–Z](#4-cách-cài-đặt-từ-a–z)
5. [Cách dùng trên điện thoại / máy tính qua web](#5-cách-dùng-trên-điện-thoại--máy-tính-qua-web)
6. [Câu hỏi thường gặp & xử lý sự cố](#6-câu-hỏi-thường-gặp--xử-lý-sự-cố)
7. [Giấy phép & ghi công](#7-giấy-phép--ghi-công)

---

## 1. Tool này là gì?

**PSVietHoa Overlays Plus** là một công cụ tất cả trong một (All-in-One) chạy **hoàn toàn trên máy PlayStation 5 (PS5)** đã bị crack (jailbreak).

Nó giúp bạn:

* **Dịch game tiếng Việt** ngay trên màn hình TV, không cần máy tính hay thẻ quay hình (capture card).
* **Nghe giọng đọc AI tiếng Việt** kể lại nội dung game (thuyết minh).
* **Xem chỉ số hiệu năng** (FPS, nhiệt độ, RAM...) đè lên màn hình khi chơi game.
* **Sử dụng mã chiêu (cheat)** trong game.
* **Chặn máy chủ cập nhật của Sony** để không bị bắt buộc nâng cấp hệ thống.

**Điểm đặc biệt:** Tất cả mọi việc diễn ra ngay bên trong PS5. Bạn chỉ cần dùng điện thoại để quét mã QR hiện trên TV và điều khiển qua trình duyệt web. Không cần mở PC, không cần Remote Play, không cần phần mềm thêm nào trên máy tính.

---

## 2. Tóm tắt 6 nhóm tính năng chính

| Nhóm | Tính năng | Tóm tắt một câu |
|------|-----------|-----------------|
| **A** | Dịch game | Dịch chữ tiếng Anh/ngoại ngữ trong game thành tiếng Việt, hiển thị dưới dạng phụ đề trên TV. |
| **B** | Thuyết minh AI | 30 giọng đọc AI tiếng Việt đọc to nội dung phụ đề hoặc thoại game. |
| **C** | Chế độ 0 ms | Cho game đã có tiếng Việt sẵn, đọc thẳng chữ trên màn hình mà không cần dịch. |
| **D** | OSD & Quạt | Hiển thị FPS, nhiệt độ CPU/GPU/SSD, RAM, công suất... và điều khiển tốc độ quạt làm mát. |
| **E** | Cheat Hub | Nhập mã chiêu (máu không hết, tiền không giảm...) trực tiếp trong game. |
| **F** | Chặn DNS | Ngăn PS5 kết nối tới máy chủ cập nhật firmware của Sony. |

---

## 3. Chi tiết từng tính năng

---

### 3.1 Dịch game tiếng Việt (Offline & AI Online)

Đây là tính năng cốt lõi của công cụ. Nó giúp dịch nội dung game từ tiếng Anh (hoặc ngôn ngữ khác) sang tiếng Việt và hiển thị lên màn hình TV như phụ đề phim.

#### Ba lớp dịch (hệ thống 3 tầng)

Công cụ dùng **ba lớp** để dịch, theo thứ tự từ nhanh nhất đến chậm nhất:

| Tầng | Tên | Tốc độ | Mô tả dễ hiểu |
|------|-----|--------|---------------|
| **Tầng 1** | Bộ câu Việt hóa sẵn có (Offline) | **0.05 ms** (không thể nhanh hơn) | Có sẵn hàng trăm nghìn câu dịch trong máy. Khi gặp câu nào trùng khớp, hiển thị ngay lập tức, không cần internet. |
| **Tầng 2** | Bộ nhớ đệm (Cache) | **0.1 ms** | Những câu đã từng dịch qua AI sẽ được lưu lại. Lần sau gặp câu đó, hiển thị tức thì không cần gọi AI lại. |
| **Tầng 3** | Dịch AI Online qua internet | ~500–900 ms | Câu mới chưa có trong bộ sưu tập sẽ được gửi lên máy chủ AI (Gemini, Groq, DeepSeek...) để dịch, sau đó lưu lại cho lần sau. |

#### Ví dụ thực tế

Bạn đang chơi game nhân vật nói: *"Press X to continue"*.

1. Công cụ quét màn hình, nhận ra chữ tiếng Anh.
2. Tìm trong bộ sưu tập sẵn có → thấy có câu "Nhấn X để tiếp tục".
3. Hiển thị phụ đề tiếng Việt trên TV trong vòng chưa genug nháy mắt.

Nếu câu chưa từng có, công cụ sẽ gửi lên AI online, nhận câu dịch rồi hiển thị. Lần sau bạn chơi lại, câu đó sẽ hiện ngay không cần chờ AI.

#### Các mô hình AI được hỗ trợ

Bạn có thể chọn một trong các dịch vụ AI sau (cần nhập API key, trừ Google Free):

* **Google Gemini 3.5** – Khuyên dùng, dịch nhanh và hiểu rõ ngữ cảnh tiếng Việt.
* **Groq Cloud** – Rất nhanh.
* **DeepSeek / OpenAI / OpenRouter** – Các mô hình AI lớn khác.
* **Google Free** – Dịch miễn phí, không cần nhập API key (dành cho người chưa có key).

#### 224 hồ sơ game đi kèm sẵn

Công cụ đã tích hợp sẵn thông tin chi tiết cho **224 tựa game** trên PS5, bao gồm:
* Mã nhận diện tự động của đĩa game (PPSA, CUSA).
* Từ điển nhân vật, địa danh (ví dụ: Kratos xưng mình là "ta", con gọi là "con").
* 270 câu giao diện/menu chung dùng trong nhiều game.

#### 14 bộ Việt hóa Offline đi kèm sẵn (tổng 916.629 câu)

Trong gói cài đặt đầy đủ (**Full**) đã có sẵn 14 bộ dữ liệu dịch cho các game nổi tiếng:

| # | Tên game | Số câu đã dịch |
|---|----------|----------------|
| 1 | Grand Theft Auto VI | 629.280 câu |
| 2 | Call of Duty: Modern Warfare 4 | 43.380 câu |
| 3 | Marvel's Spider-Man Remastered | 42.777 câu |
| 4 | God of War / God of War Ragnarök | 41.739 câu |
| 5 | Marvel's Wolverine | 38.131 câu |
| 6 | Marvel's Spider-Man: Miles Morales | 21.985 câu |
| 7 | Dying Light: The Beast | 21.715 câu |
| 8 | Far Cry 4 | 17.236 câu |
| 9 | Far Cry 3 Classic Edition | 14.794 câu |
| 10 | Stellar Blade | 12.303 câu |
| 11 | Split Fiction | 11.160 câu |
| 12 | Onimusha: Way of the Sword | 8.885 câu |
| 13 | It Takes Two | 8.145 câu |
| 14 | Alan Wake Remastered | 5.099 câu |

> Các game còn lại trong danh sách 224 game đều có từ điển nhân vật và có thể kết hợp cùng AI Online để dịch chuẩn.

---

### 3.2 Thuyết minh giọng đọc AI tiếng Việt

Tính năng này đọc to nội dung trong game bằng giọng người AI tiếng Việt. Bạn không cần đọc phụ đề bằng mắt, chỉ cần nghe là biết game đang nói gì.

#### 30 giọng đọc có sẵn

Giọng đọc chia làm 4 nhóm:

| Nhóm | Số giọng | Một số ví dụ | Đặc điểm |
|------|---------|--------------|----------|
| **Kokoro-Vi-Lite** | 2 giọng | Diễm Trinh (nữ Bắc), Đức Duy (nam Bắc) | Giọng tự nhiên, truyền cảm, 24kHz. |
| **Trà Đá 10M** | 11 giọng | Minh Nam, Ái Hân, Yến Nhi (3 giọng Miền Nam), Game·Nam, Review Phim, Kể Chuyện, Bản Tin... | Rất nhanh (gấp 21 lần thời gian thực), phù hợp trò chơi cần phản hồi ngay. |
| **Piper VITS** | 6 giọng | Hạt Dẻ, Quang Huy, Đại Hải, Ly Ly, Thu Hà, Yến Nhi (Miền Nam) | Giọng rõ ràng, MIT License. |
| **VieNeu Stream** | 11 giọng | Các giọng đọc phong phú khác | Hỗ trợ nhiều phong cách đọc. |

#### Cách dùng

1.Vào tab **Thuyết minh** trên điện thoại.
2. Chọn giọng đọc bạn thích.
3. Bật công tắc **Quét và nhận dạng chữ trên màn hình tự động**.
4. Công cụ sẽ đọc to phụ đề hoặc thoại game bằng giọng đã chọn.

Bạn cũng có thể chọn **không đọc tên nhân vật ở đầu câu** (ví dụ: bỏ qua "KRATOS:" hay "ATREUS:").

---

### 3.3 Chế độ 0 ms cho game đã có sẵn tiếng Việt

Nếu bạn chơi các bản game đã được Việt hóa sẵn (cài PKG Việt hóa), bạn không cần dịch nữa. Chế độ này giúp:

* Đọc thẳng chữ tiếng Việt đang hiển thị trên màn hình game.
**Không cần dịch**, không cần gọi AI, không tốn thời gian chờ.
* Tự động ẩn hộp phụ đề đè trên TV để không che giấu chữ Việt gốc của game.
* Tốc độ phản hồi **0 ms** (xử lý ngay lập tức).

**Khi nào dùng:** Khi chơi game đã có tiếng Việt sẵn và bạn muốn nghe giọng đọc AI thay vì đọc bằng mắt.

---

### 3.4 OSD: Theo dõi FPS, nhiệt độ, RAM và điều khiển quạt

**OSD (On-Screen Display)** là thanh chỉ số hiển thị góc màn hình khi bạn chơi game, giống như bảng thông số trong game chuyên nghiệp.

#### 12 chỉ số được theo dõi

| STT | Chỉ số | Ý nghĩa dễ hiểu |
|-----|--------|-----------------|
| 1 | **FPS** | Số khung hình mỗi giây. Cao càng mượt. |
| 2 | **CPU** | Nhiệt độ bộ xử lý chính. |
| 3 | **LOAD** | Mức độ sử dụng CPU (tải trọng). |
| 4 | **CCLK** | Tốc độ xử lý của CPU (MHz). |
| 5 | **GPU** | Nhiệt độ chip gráfics. |
| 6 | **GCLK** | Tốc độ chip gráfics (MHz). |
| 7 | **RAM** | Dung lượng bộ nhớ RAM đang dùng. |
| 8 | **VRAM** | Dung lượng bộ nhớ gráfics đang dùng. |
| 9 | **SSD** | Nhiệt độ ổ cứng M.2 SSD (nếu có cắm). |
| 10 | **FAN** | Tốc độ quạt làm mát (%). |
| 11 | **PWR** | Công suất điện năng tiêu thụ (Watt). |
| 12 | **IP** | Địa chỉ IP của PS5 trong mạng nhà bạn. |

#### Điều khiển quạt

Bạn có thể điều chỉnh mục tiêu nhiệt độ để quạt làm mát làm việc mạnh hơn hoặc nhẹ hơn, giúp PS5 không quá nóng khi chơi game lâu.

> Lưu ý: Nhịp quét giảm xuống khi đang chơi game để không làm giảm hiệu năng, và tăng lên khi bạn mở menu cài đặt để thao tác mượt mà.

---

### 3.5 Cheat Hub – Mã chiêu game trong game

Tính năng cho phép bạn nhập và bật mã chiêu (cheat code) trực tiếp trong game, ví dụ:

* Máu không giảm.
* Tiền không exhausted.
* Vô tử, không bị kẻ thù tấn công.

Công cụ tự động đọc file cheat từ thư mục trên PS5 và áp dụng cho mã đĩa & phiên bản game bạn đang chơi.

---

### 3.6 Chặn DNS cập nhật của Sony

Sony thường phát hành bản cập nhật firmware cho PS5. Nếu bạn không muốn máy tự động cập nhật (ví dụ để giữ trạng thái jailbreak), tính năng này sẽ:

* Chặn PS5 kết nối tới máy chủ cập nhật của Sony.
* Vẫn cho phép kết nối tới các máy chủ dịch AI (Gemini, Groq...) để tính năng dịch game hoạt động bình thường.

Máy chủ chặn chạy tại địa chỉ `127.0.0.1` (trong chính PS5).

---

### 3.7 Điều khiển bằng tay cầm DualSense trong game

Bạn không cần cầm điện thoại khi đang chơi. Tất cả tính năng quan trọng đều điều khiển được bằng tay cầm DualSense trên màn hình TV:

| Nút / Thao tác | Chức năng |
|----------------|-----------|
| Giữ **L1 + R1** (~0.6 giây) | Mở / Đóng menu PSVietHoa trong game |
| **L2 / R2** | Chuyển nhanh giữa các tab (Tổng quan, Dịch game, Thuyết minh, Cheat) |
| **D-Pad Lên / Xuống** | Di chuyển giữa các dòng cài đặt |
| **× hoặc D-Pad Trái / Phải** | Bật/tắt phụ đề, đổi chế độ dịch, đổi cỡ chữ, bật mã cheat... |
| **○** | Quay về tab Tổng quan hoặc đóng menu |
| Giữ **L3 + R3** (~1 giây) | Mở trình chỉnh khung vùng đọc chữ trực tiếp trên TV |

> Khi mở menu, công cụ tự động khóa tay cầm để nhân vật trong game không bị di chuyển vô tình.

---

### 3.8 Tùy chỉnh phụ đề tiếng Việt trên màn hình TV

Bạn có thể thay đổi cách phụ đề hiển thị trên TV:

* **Vị trí:** Đè trực tiếp lên dòng chữ gốc của game HOẶC để cố định ở đáy màn hình.
* **Cỡ chữ:** Từ 20 đến 54 pixel.
* **Nền:** Tùy chỉnh độ đậm của hộp màu đen sau chữ (0–100%).
* **Màu chữ:** Chọn màu bạn thích.
* **Hiện câu gốc:** Bật/tắt hiển thị câu tiếng Anh/source phía trên câu dịch.

---

### 3.9 Thêm gói Việt hóa cho game mới

Nếu bạn có một tựa game chưa có trong danh sách 14 bộ sẵn có, bạn có thể tự tạo file dịch:

1. Tạo file văn bản đuôi **.tsv**, mỗi dòng chứa:
   * Câu tiếng Anh gốc, khoảng cách Tab, câu tiếng Việt.
   * Ví dụ: `Press X to continue` → `Nhấn X để tiếp tục`
2. Vào tab **Dịch game** trên điện thoại → chọn game → nhấn **Tải file .tsv**.
3. File sẽ được lưu vào PS5 và công cụ sẽ dùng ngay lập tức.

---

## 4. Cách cài đặt từ A–Z

### Yêu cầu trước khi cài

* Máy PS5 (Fat / Slim / Pro) đã jailbreak với **elfldr** và **kstuff**.
* Phần mềm FTP (FileZilla hoặc WinSCP) trên máy tính để chép file.
* Điện thoại hoặc máy tính kết nối cùng mạng Wi-Fi với PS5.

### Bước 1: Tải gói cài đặt

Vào mục **Releases** trên GitHub, tải một trong hai gói:

* **Full (khuyên dùng lần đầu):** Chứa đầy đủ tất cả (máy học OCR, giọng đọc, 14 bộ Việt hóa...).
* **Update-NoModels (dành cho cập nhật):** Chỉ chứa phần mềm chính và hồ sơ game, bỏ qua các file model nặng nếu bạn đã chép từ trước.

### Bước 2: Chép thư mục vào PS5

1. Giải nén file `.zip` đã tải trên máy tính.
2. Mở FileZilla/WinSCP, kết nối tới IP của PS5 qua cổng **2121** (chế độ Anonymous).
3. Chép thư mục **`thuyetminh`** vào thư mục **`/data/`** của PS5.

### Bước 3: Gửi file chính vào PS5

Mỗi lần bật máy và kích hoạt jailbreak, bạn gửi file **`psvh_overlay.elf`** tới cổng **9021** của PS5 (dùng ứng dụng gửi payload trên điện thoại hoặc lệnh PowerShell trên Windows).

### Bước 4: Quét mã QR trên TV

1. Mở bất kỳ tựa game nào.
2. Góc trên bên phải TV sẽ hiện **mã QR** trong 24 giây.
3. Dùng điện thoại quét mã QR (hoặc truy cập `http://<IP-PS5>:8386`) để bắt đầu điều khiển.

---

## 5. Cách dùng trên điện thoại / máy tính qua web

Sau khi kết nối, bạn mở trình duyệt và truy cập địa chỉ của PS5. Giao diện web chia thành các tab:

| Tab | Chức năng chính |
|-----|-----------------|
| **Dịch game** | Chọn game, chọn chế độ dịch, nhập API key AI, tùy chỉnh phụ đề. |
| **Thuyết minh** | Chọn giọng đọc, bật/tắt nói, căn khung vùng đọc chữ. |
| **Bố cục OSD & Hiệu năng** | Bật/tắt thanh chỉ số FPS, nhiệt độ..., điều khiển quạt. |
| **Cheat** | Tải và bật mã chiêu game. |
| **Chặn DNS** | Bật/tắt chặn cập nhật Sony. |
| **Hệ thống** | Đổi ngôn ngữ, gỡ cài đặt công cụ. |

---

## 6. Câu hỏi thường gặp & xử lý sự cố

**Câu 1: Vào game nhưng không thấy dịch hoặc đọc phụ đề?**
→ Kiểm tra tab **Thuyết minh** xem công tắc **Quét và nhận dạng chữ trên màn hình tự động** đã bật chưa. Bật thử **Hiện viền khung vùng đọc** để xem khung có bao quanh chữ phụ đề không.

**Câu 2: Màn hình chính của PS5 không có hình ảnh xem trước?**
→ Điều này bình thường. Màn hình chính (Home Screen) không khởi tạo bộ đệm hình ảnh game. Bạn chỉ cần **mở vào bên trong một tựa game** là ảnh sẽ xuất hiện.

**Câu 3: Dùng chặn DNS thì lưu ý gì?**
→ Danh sách chặn chỉ chặn máy chủ Sony, nên các dịch vụ AI vẫn dịch bình thường. Khi vừa khởi động lại PS5 và chưa gửi file `psvh_overlay.elf`, máy chủ DNS chưa chạy nên PS5 tạm thời không truy cập được website cho đến khi bạn nạp lại công cụ.

**Câu 4: Không muốn dùng dịch/đọc phụ đề khi chơi game đối kháng để tiết kiệm tài nguyên?**
→ Tắt công tắc tổng ở đầu tab **Thuyết minh**. Tiến trình đọc sẽ đóng hoàn toàn, trả lại 100% hiệu năng cho game, trong khi OSD và Cheat vẫn hoạt động.

---

## 7. Giấy phép & ghi công

Dự án phát hành theo giấy phép **GPL-3.0-or-later** (phi thương mại, mã nguồn mở).

Một số thành phần bên thứ khác có giấy phép riêng:
* **ONNX Runtime** – MIT
* **PP-OCRv5 (mô hình nhận dạng chữ)** – Apache-2.0
* **VieSVTR (mô hình OCR tiếng Việt)** – CC BY-NC 4.0 (phi thương mại, phải ghi công)
* **Kokoro-Vietnamese-Lite (giọng đọc AI)** – Apache-2.0
* **Trà Đá TTS (giọng đọc AI)** – CC BY-NC-SA 4.0 (phi thương mại)
* **Piper VITS (giọng đọc AI)** – MIT
* **Mbed-TLS (bảo mật kết nối)** – Apache-2.0 hoặc GPL-2.0+
* **Thiết kế giao diện `unslop`** – CC BY 4.0

---

> **Lưu ý:** Đây là công cụ phi thương mại, dùng cho mục đích cá nhân và trao đổi trong cộng đồng. Vui lòng tôn trọng bản quyền của các tác giả game và các mô hình AI bên thứ ba.
