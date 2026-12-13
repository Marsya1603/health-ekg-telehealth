# =====================================================================
#  UJI SIGNIFIKANSI STATISTIK QoS - TELEHEALTH EKG ASCON-128
#  Kelompok 1 PjBL TMJ 5A - Politeknik Negeri Jakarta
#
#  Metode 1 = MQTT Plaintext
#  Metode 2 = MQTT over WSS (TLS)
#  Metode 3 = MQTT over WSS + ASCON-128
#
#  Parameter yang diuji : Delay, Jitter, Throughput
#  Alur uji             : Normalitas (Shapiro-Wilk / Kolmogorov-Smirnov)
#                         -> Homogenitas varians (Levene, median-centered)
#                         -> One-Way ANOVA / Welch ANOVA / Kruskal-Wallis
#                         -> Post-hoc (Tukey HSD / pairwise t Bonferroni /
#                            pairwise Wilcoxon Bonferroni)
#                         -> Boxplot
#  Packet loss tidak diuji (hanya satu angka per metode).
#
#  Cukup base R, tidak perlu install package apa pun.
#  Cara pakai: ubah FOLDER_PROYEK di bawah, lalu klik "Source".
# =====================================================================

options(width = 250)

# ---------------- 1. PENGATURAN (cukup ubah bagian ini) --------------
FOLDER_PROYEK <- "D:/PBL 2026/Projek PBL Telehealth"   # folder yang berisi file CSV
ALPHA         <- 0.05                                   # taraf signifikansi
BIN_THROUGHPUT_DETIK <- 1                               # throughput dihitung per 1 detik

# Daftar file per sesi (path relatif terhadap FOLDER_PROYEK)
SESI <- list(
  "QoS 1 (Rumah, 00.00)" = c(
    "data-qos/qos1-rumah/qos1_rumah_metode1.csv",
    "data-qos/qos1-rumah/qos1_rumah_metode2.csv",
    "data-qos/qos1-rumah/qos1_rumah_metode3.csv"),
  "QoS 2 (Ruang riset, 14.00)" = c(
    "data-qos/qos2-riset/qos2_riset_metode1.csv",
    "data-qos/qos2-riset/qos2_riset_metode2.csv",
    "data-qos/qos2-riset/qos2_riset_metode3.csv"),
  "QoS 3 (Perpustakaan, 16.00)" = c(
    "data-qos/qos3-perpus/qos3_perpus_metode1.csv",
    "data-qos/qos3-perpus/qos3_perpus_metode2.csv",
    "data-qos/qos3-perpus/qos3_perpus_metode3.csv"),
  "QoS 4 (Poliklinik, 13.00)" = c(
    "data-qos/qos4-poli/qos4_poli_metode1.csv",
    "data-qos/qos4-poli/qos4_poli_metode2.csv",
    "data-qos/qos4-poli/qos4_poli_metode3.csv")
)
NAMA_METODE <- c("Plaintext", "WSS", "WSS+ASCON")
FOLDER_OUTPUT <- file.path(FOLDER_PROYEK, "analisis-statistik", "output")

# Bisa juga di-set lewat command line: Rscript uji_statistik_qos.R "<folder>"
args <- commandArgs(trailingOnly = TRUE)
if (length(args) >= 1) {
  FOLDER_PROYEK <- args[1]
  FOLDER_OUTPUT <- file.path(FOLDER_PROYEK, "analisis-statistik", "output")
}

# ---------------- 2. FUNGSI BACA & HITUNG QoS -------------------------
# CSV hasil ekspor Wireshark dengan format waktu "delta time displayed"
# (kolom Time = selisih waktu terhadap frame sebelumnya, frame pertama kosong).
# Kolom tambahan hasil olahan Excel (variasi delay, dsb.) diabaikan.
baca_wireshark <- function(path) {
  if (!file.exists(path)) stop("File tidak ditemukan: ", path)
  df <- read.csv(path, check.names = FALSE, stringsAsFactors = FALSE,
                 na.strings = c("", "NA"))
  df <- df[, 1:7]
  names(df) <- c("No", "Time", "Source", "Destination", "Protocol", "Length", "Info")
  df <- df[!is.na(suppressWarnings(as.numeric(df$No))), ]   # buang baris non-paket
  df$Time   <- as.numeric(gsub(",", ".", df$Time))
  df$Length <- as.numeric(df$Length)
  df
}

hitung_qos <- function(df) {
  # Delay per paket (ms) = delta time antarframe; frame pertama (kosong) dibuang
  delay <- df$Time[-1] * 1000
  # Jitter per paket (ms) = |delay_i - delay_(i-1)|  (sama dengan kolom
  # "variasi delay" di Excel)
  jitter <- abs(diff(delay))
  # Throughput per detik (kbps) = total byte dalam 1 detik x 8 / 1000
  waktu_kumulatif <- cumsum(ifelse(is.na(df$Time), 0, df$Time))
  bin <- floor(waktu_kumulatif / BIN_THROUGHPUT_DETIK)
  bin <- factor(bin, levels = 0:max(bin))           # detik tanpa paket = 0 kbps
  byte_per_bin <- tapply(df$Length, bin, sum)
  byte_per_bin[is.na(byte_per_bin)] <- 0
  thr <- as.numeric(byte_per_bin) * 8 / 1000 / BIN_THROUGHPUT_DETIK
  # Bin terakhir biasanya tidak penuh 1 detik -> dibuang agar tidak bias
  thr <- thr[-length(thr)]

  durasi <- sum(df$Time, na.rm = TRUE)
  list(
    delay = delay, jitter = jitter, throughput = thr,
    ringkas = data.frame(
      Jumlah_frame     = nrow(df),
      Durasi_s         = durasi,
      Total_byte       = sum(df$Length),
      Delay_ms         = mean(delay),
      Jitter_ms        = mean(jitter),
      Throughput_kbps  = sum(df$Length) * 8 / durasi / 1000
    )
  )
}

# ---------------- 3. FUNGSI UJI STATISTIK ----------------------------
uji_normal <- function(x) {
  # Shapiro-Wilk hanya bisa untuk 3 <= n <= 5000; di atas itu pakai KS
  if (length(x) <= 5000) {
    c(uji = "Shapiro-Wilk", p = shapiro.test(x)$p.value)
  } else {
    p <- suppressWarnings(ks.test(x, "pnorm", mean(x), sd(x))$p.value)
    c(uji = "Kolmogorov-Smirnov", p = p)
  }
}

levene <- function(nilai, grup) {
  # Levene median-centered (Brown-Forsythe) = default car::leveneTest
  dev <- abs(nilai - ave(nilai, grup, FUN = median))
  anova(lm(dev ~ grup))[["Pr(>F)"]][1]
}

label_p <- function(p) ifelse(p < 0.001, "< 0.001", paste("=", formatC(p, format = "f", digits = 4)))
fmt_p <- function(p) ifelse(p < 0.001, "< 0.001", formatC(p, format = "f", digits = 4))

uji_parameter <- function(daftar_nilai, nama_param, nama_sesi) {
  nilai <- unlist(daftar_nilai)
  grup  <- factor(rep(NAMA_METODE, lengths(daftar_nilai)), levels = NAMA_METODE)

  # (a) normalitas per metode
  norm <- sapply(daftar_nilai, uji_normal)
  p_norm <- as.numeric(norm["p", ])
  semua_normal <- all(p_norm > ALPHA)

  # (b) homogenitas varians
  p_lev <- levene(nilai, grup)
  homogen <- p_lev > ALPHA

  # (c) uji utama (ANOVA klasik selalu dihitung sebagai pembanding)
  aov_fit <- aov(nilai ~ grup)
  p_anova <- summary(aov_fit)[[1]][["Pr(>F)"]][1]
  ss <- summary(aov_fit)[[1]][["Sum Sq"]]
  eta2 <- ss[1] / sum(ss)
  p_welch <- oneway.test(nilai ~ grup, var.equal = FALSE)$p.value
  kw <- kruskal.test(nilai ~ grup)
  eps2 <- as.numeric(kw$statistic) / ((length(nilai)^2 - 1) / (length(nilai) + 1))

  if (semua_normal && homogen) {
    uji_dipakai <- "One-Way ANOVA"; p_utama <- p_anova
    tk <- TukeyHSD(aov_fit)$grup
    ph <- data.frame(Pasangan = rownames(tk), Uji_posthoc = "Tukey HSD",
                     p_value = tk[, "p adj"])
  } else if (semua_normal && !homogen) {
    uji_dipakai <- "Welch ANOVA"; p_utama <- p_welch
    pw <- pairwise.t.test(nilai, grup, pool.sd = FALSE, p.adjust.method = "bonferroni")$p.value
    ph <- posthoc_df(pw, "Welch t Bonferroni")
  } else {
    uji_dipakai <- "Kruskal-Wallis"; p_utama <- kw$p.value
    pw <- suppressWarnings(pairwise.wilcox.test(nilai, grup, p.adjust.method = "bonferroni",
                                                exact = FALSE)$p.value)
    ph <- posthoc_df(pw, "Wilcoxon Bonferroni")
  }
  ph$Sesi <- nama_sesi; ph$Parameter <- nama_param
  ph$Signifikan <- ifelse(ph$p_value < ALPHA, "Ya", "Tidak")

  ringkasan <- data.frame(
    Sesi = nama_sesi, Parameter = nama_param,
    n_Plain = length(daftar_nilai[[1]]), n_WSS = length(daftar_nilai[[2]]),
    n_ASCON = length(daftar_nilai[[3]]),
    Uji_normalitas = paste(unique(norm["uji", ]), collapse = "/"),
    p_norm_Plain = p_norm[1], p_norm_WSS = p_norm[2], p_norm_ASCON = p_norm[3],
    Data_normal = ifelse(semua_normal, "Ya", "Tidak"),
    p_Levene = p_lev, Varians_homogen = ifelse(homogen, "Ya", "Tidak"),
    p_ANOVA = p_anova, eta2_ANOVA = eta2, p_Welch = p_welch,
    p_KruskalWallis = kw$p.value, epsilon2_KW = eps2,
    Uji_dipakai = uji_dipakai, p_uji_dipakai = p_utama,
    Kesimpulan = ifelse(p_utama < ALPHA, "Berbeda signifikan", "Tidak berbeda signifikan"),
    stringsAsFactors = FALSE)

  list(ringkasan = ringkasan, posthoc = ph[, c("Sesi", "Parameter", "Uji_posthoc",
                                              "Pasangan", "p_value", "Signifikan")])
}

posthoc_df <- function(m, nama) {
  out <- data.frame()
  for (i in rownames(m)) for (j in colnames(m)) {
    if (!is.na(m[i, j])) out <- rbind(out, data.frame(Pasangan = paste0(i, "-", j),
                                                      Uji_posthoc = nama, p_value = m[i, j]))
  }
  out
}

# ---------------- 4. JALANKAN UNTUK SEMUA SESI -----------------------
dir.create(FOLDER_OUTPUT, recursive = TRUE, showWarnings = FALSE)
semua_ringkasan <- data.frame(); semua_posthoc <- data.frame(); semua_deskriptif <- data.frame()
PARAM <- c(delay = "Delay (ms)", jitter = "Jitter (ms)", throughput = "Throughput (kbps)")

for (nama_sesi in names(SESI)) {
  cat("\n=================", nama_sesi, "=================\n")
  qos <- lapply(SESI[[nama_sesi]], function(f) hitung_qos(baca_wireshark(file.path(FOLDER_PROYEK, f))))
  names(qos) <- NAMA_METODE

  desk <- do.call(rbind, lapply(qos, `[[`, "ringkas"))
  desk <- cbind(Sesi = nama_sesi, Metode = NAMA_METODE, desk)
  semua_deskriptif <- rbind(semua_deskriptif, desk)
  print(desk[, -1], row.names = FALSE, digits = 5)

  # Boxplot 3 parameter dalam satu gambar per sesi
  png(file.path(FOLDER_OUTPUT, paste0("boxplot_", gsub("[^A-Za-z0-9]+", "_", nama_sesi), ".png")),
      width = 1800, height = 650, res = 150)
  par(mfrow = c(1, 3), mar = c(4, 4.5, 3, 1), oma = c(0, 0, 2.5, 0))
  for (k in names(PARAM)) {
    dl <- lapply(qos, `[[`, k)
    hasil <- uji_parameter(dl, PARAM[[k]], nama_sesi)
    semua_ringkasan <- rbind(semua_ringkasan, hasil$ringkasan)
    semua_posthoc   <- rbind(semua_posthoc, hasil$posthoc)

    boxplot(dl, names = NAMA_METODE, outline = FALSE, col = c("#9ecae1", "#fdd0a2", "#a1d99b"),
            ylab = PARAM[[k]], main = paste0(PARAM[[k]], "\n", hasil$ringkasan$Uji_dipakai,
                                             " p ", label_p(hasil$ringkasan$p_uji_dipakai)),
            cex.main = 0.95)
    points(1:3, sapply(dl, mean), pch = 18, cex = 1.6, col = "red")
  }
  mtext(nama_sesi, outer = TRUE, line = 0.8, cex = 1.1, font = 2)
  dev.off()
}

# ---------------- 5. SIMPAN & TAMPILKAN HASIL ------------------------
write.csv(semua_deskriptif, file.path(FOLDER_OUTPUT, "1_deskriptif_qos.csv"), row.names = FALSE)
write.csv(semua_ringkasan,  file.path(FOLDER_OUTPUT, "2_ringkasan_uji_statistik.csv"), row.names = FALSE)
write.csv(semua_posthoc,    file.path(FOLDER_OUTPUT, "3_posthoc.csv"), row.names = FALSE)

tabel_p <- data.frame(
  Sesi = semua_ringkasan$Sesi, Parameter = semua_ringkasan$Parameter,
  Normal = semua_ringkasan$Data_normal, Levene = fmt_p(semua_ringkasan$p_Levene),
  ANOVA = fmt_p(semua_ringkasan$p_ANOVA), Kruskal = fmt_p(semua_ringkasan$p_KruskalWallis),
  Uji_dipakai = semua_ringkasan$Uji_dipakai, Kesimpulan = semua_ringkasan$Kesimpulan)
write.csv(tabel_p, file.path(FOLDER_OUTPUT, "4_tabel_pvalue_laporan.csv"), row.names = FALSE)

cat("\n\n================ RINGKASAN P-VALUE ================\n")
print(tabel_p, row.names = FALSE)
cat("\n================ POST-HOC (p, Bonferroni/Tukey) ================\n")
ph_print <- semua_posthoc; ph_print$p_value <- fmt_p(ph_print$p_value)
print(ph_print, row.names = FALSE)
cat("\nSemua hasil (CSV + boxplot PNG) tersimpan di:\n", normalizePath(FOLDER_OUTPUT), "\n")
