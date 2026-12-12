/* PSVIETHOA: trinh doc file cheat — xem psvh_cheat.h.
 *
 * Co mot trinh doc JSON nho tu viet o day thay vi keo cJSON vao: schema cheat
 * chi sau 3 tang, ma them mot thu vien nua la them mot thu phai build tren
 * Windows khong co make. Doi lai thi phai tu lo bo nho, nen moi ham that bai
 * deu giai phong het truoc khi tra ve.
 */
#include "psvh_cheat.h"
#include "psvh_lang.h"
#include "psvh_crypto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------- hex -- */

static int hex_digit(unsigned char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

long psvh_hex_to_bytes(const char *text, size_t text_len, uint8_t *out,
                       size_t out_cap) {
  if (!text || !out) return -1;

  size_t written = 0;
  int hi = -1;

  for (size_t i = 0; i < text_len; i++) {
    unsigned char c = (unsigned char)text[i];

    /* Dau phan cach cho phep: '-' (kieu .shn), khoang trang, xuong dong. */
    if (c == '-' || c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
        c == ',' || c == ':') {
      continue;
    }
    /* Tien to 0x / 0X giua chuoi. */
    if (c == '0' && i + 1 < text_len &&
        (text[i + 1] == 'x' || text[i + 1] == 'X') && hi < 0) {
      i++;
      continue;
    }

    int d = hex_digit(c);
    if (d < 0) return -1;

    if (hi < 0) {
      hi = d;
    } else {
      if (written >= out_cap) return -1;
      out[written++] = (uint8_t)((hi << 4) | d);
      hi = -1;
    }
  }

  if (hi >= 0) return -1; /* so chu so le -> file hong, khong doan bua */
  return (long)written;
}

static int parse_u64_hex(const char *text, size_t len, uint64_t *out) {
  uint64_t v = 0;
  int any = 0;
  size_t i = 0;

  while (i < len && (text[i] == ' ' || text[i] == '\t')) i++;
  if (i + 1 < len && text[i] == '0' && (text[i + 1] == 'x' || text[i + 1] == 'X'))
    i += 2;

  for (; i < len; i++) {
    if (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')
      break;
    int d = hex_digit((unsigned char)text[i]);
    if (d < 0) return 0;
    if (v > (UINT64_MAX - (uint64_t)d) / 16) return 0; /* tran */
    v = v * 16 + (uint64_t)d;
    any = 1;
  }

  if (!any) return 0;
  *out = v;
  return 1;
}

static void copy_trimmed(char *dst, size_t dst_size, const char *src,
                         size_t src_len) {
  if (!dst || dst_size == 0) return;
  dst[0] = '\0';
  if (!src) return;

  while (src_len > 0 && (*src == ' ' || *src == '\t' || *src == '\r' ||
                         *src == '\n')) {
    src++;
    src_len--;
  }
  while (src_len > 0) {
    char c = src[src_len - 1];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
      src_len--;
    else
      break;
  }

  size_t n = src_len < dst_size - 1 ? src_len : dst_size - 1;
  memcpy(dst, src, n);
  dst[n] = '\0';
}

static int contains_ci(const char *haystack, const char *needle) {
  size_t nl = strlen(needle);
  if (nl == 0) return 1;
  for (const char *p = haystack; *p; p++) {
    size_t i = 0;
    while (i < nl) {
      char a = p[i], b = needle[i];
      if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
      if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
      if (a != b) break;
      i++;
    }
    if (i == nl) return 1;
  }
  return 0;
}

/* --------------------------------------------------------- JSON toi gian -- */

typedef enum { JV_NULL, JV_BOOL, JV_NUM, JV_STR, JV_ARR, JV_OBJ } jv_type;

typedef struct jv {
  jv_type type;
  int boolean;
  double num;
  char *str;         /* JV_STR */
  char **keys;       /* JV_OBJ */
  struct jv **items; /* JV_ARR + JV_OBJ */
  size_t count;
} jv;

typedef struct {
  const char *p;
  const char *end;
  int depth;
} jp;

static jv *jp_value(jp *s);

static void jv_free(jv *v) {
  if (!v) return;
  if (v->str) free(v->str);
  for (size_t i = 0; i < v->count; i++) {
    if (v->keys && v->keys[i]) free(v->keys[i]);
    if (v->items) jv_free(v->items[i]);
  }
  free(v->keys);
  free(v->items);
  free(v);
}

static void jp_ws(jp *s) {
  while (s->p < s->end) {
    char c = *s->p;
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      s->p++;
    } else if (c == '/' && s->p + 1 < s->end && s->p[1] == '/') {
      /* Vai file cheat ngoai kia co chu thich kieu // — JSON chuan khong cho,
       * nhung tu choi ca file vi mot dong chu thich thi vo ly. */
      while (s->p < s->end && *s->p != '\n') s->p++;
    } else {
      break;
    }
  }
}

static jv *jv_new(jv_type t) {
  jv *v = calloc(1, sizeof(*v));
  if (v) v->type = t;
  return v;
}

/* Doc chuoi JSON, giai \" \\ \/ \b \f \n \r \t va \uXXXX (ra UTF-8). */
static char *jp_string(jp *s) {
  if (s->p >= s->end || *s->p != '"') return NULL;
  s->p++;

  size_t cap = 32, len = 0;
  char *out = malloc(cap);
  if (!out) return NULL;

  while (s->p < s->end && *s->p != '"') {
    unsigned code = 0;
    char buf[4];
    int n = 1;

    if (*s->p == '\\') {
      s->p++;
      if (s->p >= s->end) break;
      switch (*s->p) {
        case 'n': buf[0] = '\n'; break;
        case 't': buf[0] = '\t'; break;
        case 'r': buf[0] = '\r'; break;
        case 'b': buf[0] = '\b'; break;
        case 'f': buf[0] = '\f'; break;
        case '"': buf[0] = '"'; break;
        case '\\': buf[0] = '\\'; break;
        case '/': buf[0] = '/'; break;
        case 'u': {
          if (s->p + 4 >= s->end) { free(out); return NULL; }
          for (int k = 1; k <= 4; k++) {
            int d = hex_digit((unsigned char)s->p[k]);
            if (d < 0) { free(out); return NULL; }
            code = code * 16 + (unsigned)d;
          }
          s->p += 4;
          if (code < 0x80) {
            buf[0] = (char)code;
            n = 1;
          } else if (code < 0x800) {
            buf[0] = (char)(0xc0 | (code >> 6));
            buf[1] = (char)(0x80 | (code & 0x3f));
            n = 2;
          } else {
            buf[0] = (char)(0xe0 | (code >> 12));
            buf[1] = (char)(0x80 | ((code >> 6) & 0x3f));
            buf[2] = (char)(0x80 | (code & 0x3f));
            n = 3;
          }
          break;
        }
        default: buf[0] = *s->p; break;
      }
      s->p++;
    } else {
      buf[0] = *s->p++;
    }

    if (len + (size_t)n + 1 > cap) {
      while (len + (size_t)n + 1 > cap) cap *= 2;
      char *nb = realloc(out, cap);
      if (!nb) { free(out); return NULL; }
      out = nb;
    }
    memcpy(out + len, buf, (size_t)n);
    len += (size_t)n;
  }

  if (s->p >= s->end || *s->p != '"') { free(out); return NULL; }
  s->p++;
  out[len] = '\0';
  return out;
}

static int jv_push(jv *v, char *key, jv *item) {
  jv **ni = realloc(v->items, (v->count + 1) * sizeof(*ni));
  if (!ni) return 0;
  v->items = ni;

  if (key) {
    char **nk = realloc(v->keys, (v->count + 1) * sizeof(*nk));
    if (!nk) return 0;
    v->keys = nk;
    v->keys[v->count] = key;
  }

  v->items[v->count] = item;
  v->count++;
  return 1;
}

static jv *jp_container(jp *s, int is_obj) {
  char open = is_obj ? '{' : '[';
  char close = is_obj ? '}' : ']';

  if (s->p >= s->end || *s->p != open) return NULL;
  s->p++;

  jv *v = jv_new(is_obj ? JV_OBJ : JV_ARR);
  if (!v) return NULL;

  jp_ws(s);
  if (s->p < s->end && *s->p == close) {
    s->p++;
    return v;
  }

  for (;;) {
    jp_ws(s);
    char *key = NULL;

    if (is_obj) {
      key = jp_string(s);
      if (!key) { jv_free(v); return NULL; }
      jp_ws(s);
      if (s->p >= s->end || *s->p != ':') { free(key); jv_free(v); return NULL; }
      s->p++;
    }

    jp_ws(s);
    jv *item = jp_value(s);
    if (!item) { free(key); jv_free(v); return NULL; }
    if (!jv_push(v, key, item)) {
      free(key);
      jv_free(item);
      jv_free(v);
      return NULL;
    }

    jp_ws(s);
    if (s->p < s->end && *s->p == ',') {
      s->p++;
      continue;
    }
    if (s->p < s->end && *s->p == close) {
      s->p++;
      return v;
    }
    jv_free(v);
    return NULL;
  }
}

static jv *jp_value(jp *s) {
  jp_ws(s);
  if (s->p >= s->end) return NULL;

  /* Chong de quy sau lam no stack — file cheat hong co the long vo han. */
  if (s->depth > 32) return NULL;

  char c = *s->p;

  if (c == '{' || c == '[') {
    s->depth++;
    jv *v = jp_container(s, c == '{');
    s->depth--;
    return v;
  }
  if (c == '"') {
    char *str = jp_string(s);
    if (!str) return NULL;
    jv *v = jv_new(JV_STR);
    if (!v) { free(str); return NULL; }
    v->str = str;
    return v;
  }
  if (!strncmp(s->p, "true", 4) && s->end - s->p >= 4) {
    s->p += 4;
    jv *v = jv_new(JV_BOOL);
    if (v) v->boolean = 1;
    return v;
  }
  if (!strncmp(s->p, "false", 5) && s->end - s->p >= 5) {
    s->p += 5;
    jv *v = jv_new(JV_BOOL);
    return v;
  }
  if (!strncmp(s->p, "null", 4) && s->end - s->p >= 4) {
    s->p += 4;
    return jv_new(JV_NULL);
  }

  /* So */
  {
    char tmp[64];
    size_t n = 0;
    while (s->p < s->end && n < sizeof(tmp) - 1 &&
           (strchr("+-0123456789.eE", *s->p) != NULL)) {
      tmp[n++] = *s->p++;
    }
    if (n == 0) return NULL;
    tmp[n] = '\0';
    jv *v = jv_new(JV_NUM);
    if (v) v->num = strtod(tmp, NULL);
    return v;
  }
}

static const jv *jv_get(const jv *obj, const char *key) {
  if (!obj || obj->type != JV_OBJ || !obj->keys) return NULL;
  for (size_t i = 0; i < obj->count; i++) {
    if (obj->keys[i] && !strcmp(obj->keys[i], key)) return obj->items[i];
  }
  return NULL;
}

static const char *jv_str(const jv *obj, const char *key) {
  const jv *v = jv_get(obj, key);
  return (v && v->type == JV_STR) ? v->str : NULL;
}

/* ----------------------------------------------------------- mo hinh ra ---- */

static int cheat_push_patch(psvh_cheat_t *c, const psvh_patch_t *p) {
  psvh_patch_t *np =
      realloc(c->patches, (c->patch_count + 1) * sizeof(*np));
  if (!np) return 0;
  c->patches = np;
  c->patches[c->patch_count++] = *p;
  return 1;
}

static int file_push_cheat(psvh_cheatfile_t *cf, const psvh_cheat_t *c) {
  psvh_cheat_t *nc = realloc(cf->cheats, (cf->cheat_count + 1) * sizeof(*nc));
  if (!nc) return 0;
  cf->cheats = nc;
  cf->cheats[cf->cheat_count++] = *c;
  return 1;
}

static void patch_free(psvh_patch_t *p) {
  free(p->on);
  free(p->off);
  free(p->orig);
  p->on = p->off = p->orig = NULL;
}

void psvh_cheat_free(psvh_cheatfile_t *cf) {
  if (!cf) return;
  for (uint32_t i = 0; i < cf->cheat_count; i++) {
    psvh_cheat_t *c = &cf->cheats[i];
    for (uint32_t j = 0; j < c->patch_count; j++) patch_free(&c->patches[j]);
    free(c->patches);
  }
  free(cf->cheats);
  free(cf);
}

/* Doc mot cap on/off hex thanh mot psvh_patch_t. Tra ve 1 neu dung duoc. */
static int make_patch(uint64_t offset, int section, int absolute,
                      const char *on_text, size_t on_len,
                      const char *off_text, size_t off_len,
                      psvh_patch_t *out) {
  uint8_t on_buf[PSVH_PATCH_MAX_BYTES];
  uint8_t off_buf[PSVH_PATCH_MAX_BYTES];

  memset(out, 0, sizeof(*out));

  long on_n = psvh_hex_to_bytes(on_text, on_len, on_buf, sizeof(on_buf));
  if (on_n <= 0) return 0;

  long off_n = 0;
  if (off_text && off_len > 0) {
    off_n = psvh_hex_to_bytes(off_text, off_len, off_buf, sizeof(off_buf));
    if (off_n < 0) off_n = 0;
  }

  /* Byte tat phai dai bang byte bat, khong thi tat se khong phuc hoi het —
   * nhung day la loi cua file, khong phai ly do bo ca cheat: luc tat minh se
   * doc lai hien truong truoc khi ghi. */
  if (off_n != on_n) off_n = 0;

  out->offset = offset;
  out->section = section;
  out->absolute = absolute;
  out->len = (uint32_t)on_n;

  out->on = malloc((size_t)on_n);
  if (!out->on) return 0;
  memcpy(out->on, on_buf, (size_t)on_n);

  if (off_n > 0) {
    out->off = malloc((size_t)off_n);
    if (!out->off) {
      free(out->on);
      out->on = NULL;
      return 0;
    }
    memcpy(out->off, off_buf, (size_t)off_n);
  }
  return 1;
}

static void cheat_mark_mastercode(psvh_cheat_t *c) {
  c->is_mastercode = contains_ci(c->name, "mastercode") ||
                     contains_ci(c->name, "master code");
}

/* ------------------------------------------------------------ JSON -> mo hinh */

static psvh_cheatfile_t *parse_json(const char *data, size_t len, char *err,
                                    size_t err_size) {
  jp s = {data, data + len, 0};
  jv *root = jp_value(&s);

  if (!root || root->type != JV_OBJ) {
    snprintf(err, err_size, "%s", PSVH_T("File JSON không đọc được (gốc không phải một đối tượng)",
                                        "Unreadable JSON file (root is not an object)"));
    jv_free(root);
    return NULL;
  }

  psvh_cheatfile_t *cf = calloc(1, sizeof(*cf));
  if (!cf) {
    snprintf(err, err_size, "%s", PSVH_T("Hết bộ nhớ", "Out of memory"));
    jv_free(root);
    return NULL;
  }
  cf->format = PSVH_FMT_JSON;

  const char *v;
  if ((v = jv_str(root, "id"))) copy_trimmed(cf->title_id, sizeof(cf->title_id), v, strlen(v));
  if ((v = jv_str(root, "version"))) copy_trimmed(cf->version, sizeof(cf->version), v, strlen(v));
  if ((v = jv_str(root, "name"))) copy_trimmed(cf->game_name, sizeof(cf->game_name), v, strlen(v));
  if ((v = jv_str(root, "process"))) copy_trimmed(cf->process, sizeof(cf->process), v, strlen(v));

  const jv *mods = jv_get(root, "mods");
  if (!mods || mods->type != JV_ARR) {
    snprintf(err, err_size, "%s", PSVH_T("File JSON không có mảng \"mods\"",
                                        "JSON file has no \"mods\" array"));
    jv_free(root);
    psvh_cheat_free(cf);
    return NULL;
  }

  for (size_t i = 0; i < mods->count; i++) {
    const jv *mod = mods->items[i];
    if (!mod || mod->type != JV_OBJ) continue;

    /* Chi lam kieu checkbox. Cac kieu khac (slider, dropdown) can gia tri do
     * nguoi dung nhap, chua lam — bo qua co y, khong hien ra menu de khong
     * bay ra mot cong tac bam vao khong chay. */
    const char *type = jv_str(mod, "type");
    if (type && *type && strcmp(type, "checkbox") != 0) continue;

    const jv *mem = jv_get(mod, "memory");
    if (!mem || mem->type != JV_ARR || mem->count == 0) continue;

    psvh_cheat_t c;
    memset(&c, 0, sizeof(c));
    if ((v = jv_str(mod, "name"))) copy_trimmed(c.name, sizeof(c.name), v, strlen(v));
    if ((v = jv_str(mod, "description")))
      copy_trimmed(c.description, sizeof(c.description), v, strlen(v));
    if (!c.name[0]) snprintf(c.name, sizeof(c.name), "Cheat %u", (unsigned)(i + 1));

    for (size_t j = 0; j < mem->count; j++) {
      const jv *e = mem->items[j];
      if (!e || e->type != JV_OBJ) continue;

      const char *off_s = jv_str(e, "offset");
      const char *on_s = jv_str(e, "on");
      const char *of_s = jv_str(e, "off");
      if (!off_s || !on_s) continue;

      uint64_t offset = 0;
      if (!parse_u64_hex(off_s, strlen(off_s), &offset)) continue;

      int section = -1;
      const jv *sec = jv_get(e, "section");
      if (sec && sec->type == JV_NUM) section = (int)sec->num;
      else if (sec && sec->type == JV_STR) section = atoi(sec->str);

      int absolute = 0;
      const jv *abs_v = jv_get(e, "absolute");
      if (abs_v && abs_v->type == JV_BOOL) absolute = abs_v->boolean;

      psvh_patch_t p;
      if (make_patch(offset, section, absolute, on_s, strlen(on_s), of_s,
                     of_s ? strlen(of_s) : 0, &p)) {
        if (!cheat_push_patch(&c, &p)) patch_free(&p);
      }
    }

    if (c.patch_count == 0) continue;
    cheat_mark_mastercode(&c);
    if (!file_push_cheat(cf, &c)) {
      for (uint32_t k = 0; k < c.patch_count; k++) patch_free(&c.patches[k]);
      free(c.patches);
    }
  }

  jv_free(root);

  if (cf->cheat_count == 0) {
    snprintf(err, err_size, "%s", PSVH_T("Đọc được file JSON nhưng không có cheat nào dùng được",
                                        "JSON file read, but it has no usable cheats"));
    psvh_cheat_free(cf);
    return NULL;
  }
  return cf;
}

/* ------------------------------------------------------------- XML -> mo hinh */

/* Tim <name ...> hoac <name> ke tu `from`, trong pham vi [from, end).
 * Phai kiem tra ky tu NGAY SAU ten: khong the de "<Cheat" khop "<Cheatline". */
static const char *xml_open(const char *from, const char *end,
                            const char *name) {
  size_t nl = strlen(name);
  for (const char *p = from; p && p + nl + 1 < end; p++) {
    p = memchr(p, '<', (size_t)(end - p));
    if (!p || p + nl + 1 >= end) return NULL;
    if (memcmp(p + 1, name, nl) != 0) continue;
    char after = p[1 + nl];
    if (after == '>' || after == ' ' || after == '\t' || after == '\r' ||
        after == '\n' || after == '/')
      return p;
  }
  return NULL;
}

/* Tim </name> — cung bay nhu tren: "</Cheat>" vs "</Cheatline>". */
static const char *xml_close(const char *from, const char *end,
                             const char *name) {
  size_t nl = strlen(name);
  for (const char *p = from; p && p + nl + 2 < end; p++) {
    p = memchr(p, '<', (size_t)(end - p));
    if (!p || p + nl + 2 >= end) return NULL;
    if (p[1] != '/') continue;
    if (memcmp(p + 2, name, nl) != 0) continue;
    if (p[2 + nl] == '>') return p;
  }
  return NULL;
}

/* Giai cac thuc the XML pho bien tai cho (ket qua luon ngan hon dau vao). */
static void xml_unescape(char *s) {
  char *w = s;
  for (char *r = s; *r;) {
    if (*r != '&') {
      *w++ = *r++;
      continue;
    }
    if (!strncmp(r, "&amp;", 5)) { *w++ = '&'; r += 5; }
    else if (!strncmp(r, "&lt;", 4)) { *w++ = '<'; r += 4; }
    else if (!strncmp(r, "&gt;", 4)) { *w++ = '>'; r += 4; }
    else if (!strncmp(r, "&quot;", 6)) { *w++ = '"'; r += 6; }
    else if (!strncmp(r, "&apos;", 6)) { *w++ = '\''; r += 6; }
    else if (!strncmp(r, "&#39;", 5)) { *w++ = '\''; r += 5; }
    else { *w++ = *r++; }
  }
  *w = '\0';
}

/* Gia tri thuoc tinh trong the mo tai `tag` (den dau '>'). */
static int xml_attr(const char *tag, const char *end, const char *attr,
                    char *out, size_t out_size) {
  char needle[64];
  const char *tag_end = memchr(tag, '>', (size_t)(end - tag));
  if (!tag_end) return 0;

  for (int q = 0; q < 2; q++) {
    char quote = q == 0 ? '"' : '\'';
    snprintf(needle, sizeof(needle), "%s=%c", attr, quote);
    size_t nl = strlen(needle);

    for (const char *p = tag; p + nl < (size_t)(tag_end - tag) + tag; p++) {
      if (memcmp(p, needle, nl) != 0) continue;
      /* Tranh khop duoi chuoi: ky tu truoc phai la khoang trang hoac '<'. */
      if (p != tag && p[-1] != ' ' && p[-1] != '\t' && p[-1] != '\n' &&
          p[-1] != '\r')
        continue;
      const char *val = p + nl;
      const char *vend = memchr(val, quote, (size_t)(tag_end - val));
      if (!vend) continue;
      copy_trimmed(out, out_size, val, (size_t)(vend - val));
      xml_unescape(out);
      return 1;
    }
  }
  return 0;
}

/* Noi dung van ban cua the con <name>...</name> trong [from, end). */
static int xml_child_text(const char *from, const char *end, const char *name,
                          const char **text, size_t *text_len) {
  const char *o = xml_open(from, end, name);
  if (!o) return 0;
  const char *gt = memchr(o, '>', (size_t)(end - o));
  if (!gt) return 0;
  if (gt > o && gt[-1] == '/') { /* <Tag/> — rong */
    *text = gt;
    *text_len = 0;
    return 1;
  }
  const char *c = xml_close(gt, end, name);
  if (!c) return 0;
  *text = gt + 1;
  *text_len = (size_t)(c - (gt + 1));
  return 1;
}

static psvh_cheatfile_t *parse_shn(const char *data, size_t len, int format,
                                   char *err, size_t err_size) {
  const char *end = data + len;
  const char *trainer = xml_open(data, end, "Trainer");

  if (!trainer) {
    snprintf(err, err_size, "%s", PSVH_T("File XML không có thẻ <Trainer>",
                                        "XML file has no <Trainer> tag"));
    return NULL;
  }

  psvh_cheatfile_t *cf = calloc(1, sizeof(*cf));
  if (!cf) {
    snprintf(err, err_size, "%s", PSVH_T("Hết bộ nhớ", "Out of memory"));
    return NULL;
  }
  cf->format = format;

  xml_attr(trainer, end, "Cusa", cf->title_id, sizeof(cf->title_id));
  xml_attr(trainer, end, "Version", cf->version, sizeof(cf->version));
  xml_attr(trainer, end, "Game", cf->game_name, sizeof(cf->game_name));
  xml_attr(trainer, end, "Process", cf->process, sizeof(cf->process));

  /* Game="EP9000-PPSA01474_00-RATCHETCLANKRIFT" — neu khong co Cusa thi moc
   * title id tu trong do ra. */
  if (!cf->title_id[0]) {
    const char *g = cf->game_name;
    for (size_t i = 0; g[i]; i++) {
      if ((g[i] == 'C' && g[i + 1] == 'U' && g[i + 2] == 'S' && g[i + 3] == 'A') ||
          (g[i] == 'P' && g[i + 1] == 'P' && g[i + 2] == 'S' && g[i + 3] == 'A')) {
        copy_trimmed(cf->title_id, sizeof(cf->title_id), g + i, 9);
        break;
      }
    }
  }

  const char *cursor = trainer;
  unsigned index = 0;

  while (cursor < end) {
    const char *co = xml_open(cursor, end, "Cheat");
    if (!co) break;

    const char *cc = xml_close(co, end, "Cheat");
    const char *cheat_end = cc ? cc : end;
    cursor = cc ? cc + 8 : end;
    index++;

    psvh_cheat_t c;
    memset(&c, 0, sizeof(c));
    if (!xml_attr(co, cheat_end, "Text", c.name, sizeof(c.name)))
      xml_attr(co, cheat_end, "Name", c.name, sizeof(c.name));
    xml_attr(co, cheat_end, "Description", c.description, sizeof(c.description));
    if (!c.name[0]) snprintf(c.name, sizeof(c.name), "Cheat %u", index);

    const char *line = co;
    while (line < cheat_end) {
      const char *lo = xml_open(line, cheat_end, "Cheatline");
      if (!lo) break;
      const char *lc = xml_close(lo, cheat_end, "Cheatline");
      const char *line_end = lc ? lc : cheat_end;
      line = lc ? lc + 12 : cheat_end;

      const char *off_t = NULL, *on_t = NULL, *of_t = NULL, *sec_t = NULL,
                 *abs_t = NULL;
      size_t off_l = 0, on_l = 0, of_l = 0, sec_l = 0, abs_l = 0;

      if (!xml_child_text(lo, line_end, "Offset", &off_t, &off_l)) continue;
      if (!xml_child_text(lo, line_end, "ValueOn", &on_t, &on_l)) continue;
      xml_child_text(lo, line_end, "ValueOff", &of_t, &of_l);
      xml_child_text(lo, line_end, "Section", &sec_t, &sec_l);
      xml_child_text(lo, line_end, "Absolute", &abs_t, &abs_l);

      uint64_t offset = 0;
      if (!parse_u64_hex(off_t, off_l, &offset)) continue;

      int section = -1;
      if (sec_t && sec_l > 0) {
        char tmp[16];
        copy_trimmed(tmp, sizeof(tmp), sec_t, sec_l);
        if (tmp[0]) section = atoi(tmp);
      }

      int absolute = 0;
      if (abs_t && abs_l > 0) {
        char tmp[16];
        copy_trimmed(tmp, sizeof(tmp), abs_t, abs_l);
        absolute = (tmp[0] == '1' || tmp[0] == 't' || tmp[0] == 'T');
      }

      psvh_patch_t p;
      if (make_patch(offset, section, absolute, on_t, on_l, of_t, of_l, &p)) {
        if (!cheat_push_patch(&c, &p)) patch_free(&p);
      }
    }

    if (c.patch_count == 0) continue;
    cheat_mark_mastercode(&c);
    if (!file_push_cheat(cf, &c)) {
      for (uint32_t k = 0; k < c.patch_count; k++) patch_free(&c.patches[k]);
      free(c.patches);
    }
  }

  if (cf->cheat_count == 0) {
    snprintf(err, err_size, "%s", PSVH_T("Đọc được file XML nhưng không có cheat nào dùng được",
                                        "XML file read, but it has no usable cheats"));
    psvh_cheat_free(cf);
    return NULL;
  }
  return cf;
}

/* ------------------------------------------------------- nhan dang + vao ra */

psvh_cheatfile_t *psvh_cheat_parse(const char *data, size_t len,
                                   const char *path_for_label, char *err,
                                   size_t err_size) {
  char dummy[8];
  if (!err || err_size == 0) {
    err = dummy;
    err_size = sizeof(dummy);
  }
  err[0] = '\0';

  if (!data || len < 8) {
    snprintf(err, err_size, "%s", PSVH_T("File rỗng hoặc quá ngắn", "File is empty or too short"));
    return NULL;
  }

  /* Bo BOM va khoang trang dau de xem ky tu dau tien THAT su la gi. */
  size_t i = 0;
  if (len >= 3 && (unsigned char)data[0] == 0xef &&
      (unsigned char)data[1] == 0xbb && (unsigned char)data[2] == 0xbf)
    i = 3;
  while (i < len && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' ||
                     data[i] == '\n'))
    i++;

  psvh_cheatfile_t *cf = NULL;

  if (i < len && data[i] == '{') {
    cf = parse_json(data + i, len - i, err, err_size);
  } else if (i < len && data[i] == '<') {
    cf = parse_shn(data + i, len - i, PSVH_FMT_SHN, err, err_size);
  } else {
    /* Khong phai JSON, khong phai XML -> coi la .mc4 da ma hoa. */
    size_t xml_len = 0;
    char *xml = psvh_mc4_to_xml(data, len, &xml_len);
    if (!xml) {
      snprintf(err, err_size,
               "%s", PSVH_T("Không nhận ra định dạng: không phải JSON, không phải XML, cũng không giải mã được như .mc4",
                            "Unknown format: not JSON, not XML, and it does not decrypt as .mc4"));
      return NULL;
    }
    cf = parse_shn(xml, xml_len, PSVH_FMT_MC4, err, err_size);
    free(xml);
  }

  if (cf && path_for_label)
    copy_trimmed(cf->path, sizeof(cf->path), path_for_label,
                 strlen(path_for_label));
  return cf;
}

psvh_cheatfile_t *psvh_cheat_load(const char *path, char *err,
                                  size_t err_size) {
  char dummy[8];
  if (!err || err_size == 0) {
    err = dummy;
    err_size = sizeof(dummy);
  }
  err[0] = '\0';

  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(err, err_size, "%s", PSVH_T("Không mở được file", "Cannot open file"));
    return NULL;
  }

  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    snprintf(err, err_size, "%s", PSVH_T("Không đo được độ dài file", "Cannot get file size"));
    return NULL;
  }
  long sz = ftell(f);
  /* 8 MB la nhieu hon moi file cheat tung thay (lon nhat la 13 KB); gioi han
   * nay chi de mot file rac khong an het bo nho cua may. */
  if (sz <= 0 || sz > 8 * 1024 * 1024) {
    fclose(f);
    snprintf(err, err_size, PSVH_T("File rỗng hoặc lớn bất thường (%ld byte)",
                                  "File is empty or unusually large (%ld bytes)"), sz);
    return NULL;
  }
  rewind(f);

  char *buf = malloc((size_t)sz + 1);
  if (!buf) {
    fclose(f);
    snprintf(err, err_size, "%s", PSVH_T("Hết bộ nhớ", "Out of memory"));
    return NULL;
  }
  size_t got = fread(buf, 1, (size_t)sz, f);
  fclose(f);
  buf[got] = '\0';

  psvh_cheatfile_t *cf = psvh_cheat_parse(buf, got, path, err, err_size);
  free(buf);
  return cf;
}
