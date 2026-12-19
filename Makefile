# FUEKEY169 Makefile（コア検証用）
#
#   make / make test   コア検証ハーネスをビルドする -> build/core_test
#   make check         ビルドして同梱フィクスチャで検証する
#   make clean
#
# ここで検証するのはコア（パーサー/判定/再生/ライブラリ等）で、
# macOS (Apple Silicon) の製品ビルドは app/macos/build_app.sh で行う
# （前提物の用意は BUILDING.md 参照）。SDL2 は pkg-config から引く。
# システムに SDL2 開発パッケージが無い場合は、SDL2 の .pc ファイルが
# あるディレクトリを PKG_CONFIG_PATH で指定する:
#   PKG_CONFIG_PATH=/path/to/sdl2/lib/pkgconfig make check
#
# make check は同梱フィクスチャ（tests/fixtures/）のみで通る。
# 任意の外部実曲テストは、対象ファイルが存在する場合のみ追加で
# 実行される（下記 MIYOO_CHARTS / MIYOO_TESTS 参照）。

CC      ?= gcc
CFLAGS  ?= -std=c99 -Wall -Wextra -O2
# Makefile はコア検証（テスト）用ビルドのみ。C コア側の開発用
# 環境変数フック（FUEKEY_SND_*、FUEKEY169_UPSCALE_CACHE 等。
# src/core/devhooks.h 参照）はテストが依存するため常に有効化する。
# 配布ビルド（app/macos/build_app.sh の release）では無効
override CFLAGS += -DFUEKEY169_DEV_HOOKS
CORE    := src/core/bms.c src/core/bmson.c src/core/judge.c src/core/player.c \
           src/core/rewind.c \
           src/core/sjis.c src/core/pathutil.c src/core/sound.c \
           src/platform/loadprog.c src/core/third_party/stb_vorbis.c
LIB     := src/library/library.c src/library/config.c \
           src/library/i18n.c \
           src/library/favorites.c src/library/playlist.c \
           src/library/score.c \
           src/core/bms.c src/core/bmson.c src/core/sjis.c
SOUND   := src/core/sound.c src/core/bms.c src/core/sjis.c \
           src/core/pathutil.c src/platform/loadprog.c \
           src/core/third_party/stb_vorbis.c
# 任意の外部実曲テスト用（読み取りのみ）。環境変数で上書き可能。
# 既定の場所にファイルが無ければ、該当テストはスキップされる。
MIYOO_TESTS ?= $(HOME)/workspace/projects/miyoo-bms/tests
MIYOO_CHARTS ?= $(HOME)/workspace/projects/miyoo-bms/test-charts
# テスト実行時の TMPDIR。環境変数 TMPDIR があればそれを優先し、
# 無ければ ~/workspace/tmp（存在する場合）、それも無ければ /tmp。
TEST_TMPDIR := $(if $(TMPDIR),$(TMPDIR),$(if $(wildcard $(HOME)/workspace/tmp),$(HOME)/workspace/tmp,/tmp))
BUILD   := build

SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null || echo -lSDL2)

.PHONY: all test check clean
all: test

test: $(BUILD)/core_test $(BUILD)/library_test $(BUILD)/sound_test \
	$(BUILD)/rewind_test $(BUILD)/score_test \
	$(BUILD)/bga_image_upscale_test \
	$(BUILD)/library_group_test $(BUILD)/slice_test \
	$(BUILD)/keyflow_test $(BUILD)/letterbox_test \
	$(BUILD)/pathutil_test $(BUILD)/i18n_test \
	$(BUILD)/genbga_test

$(BUILD)/i18n_test: $(LIB) src/library/*.h tests/i18n_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/library -o $@ tests/i18n_test.c \
		$(LIB) -lm

$(BUILD)/keyflow_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/config.h tests/keyflow_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/keyflow_test.c $(GAMELIB) $(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm -lpthread

$(BUILD)/letterbox_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/config.h tests/letterbox_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/letterbox_test.c $(GAMELIB) $(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm -lpthread

# 生成映像（gen_bga）: ブリッジ実物（core_bridge.c）もリンクして
# fuekey169_chart_genbga_json 等の API ごと検証する
$(BUILD)/genbga_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/*.h \
		app/macos/Sources/CFuekeyCore/core_bridge.c \
		app/macos/Sources/CFuekeyCore/include/core_bridge.h \
		tests/genbga_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		-Iapp/macos/Sources/CFuekeyCore/include \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/genbga_test.c $(GAMELIB) \
		app/macos/Sources/CFuekeyCore/core_bridge.c \
		src/library/library.c src/library/favorites.c \
		src/library/playlist.c src/library/score.c \
		$(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm -lpthread

$(BUILD)/slice_test: $(CORE) src/core/*.h tests/slice_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core $(SDL_CFLAGS) -DHAVE_STB_VORBIS -o $@ \
		tests/slice_test.c $(CORE) $(SDL_LIBS) -lm -lpthread

$(BUILD)/core_test: $(CORE) src/core/*.h tests/core_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core $(SDL_CFLAGS) -DHAVE_STB_VORBIS -o $@ \
		tests/core_test.c $(CORE) $(SDL_LIBS) -lm -lpthread

$(BUILD)/rewind_test: $(CORE) src/core/*.h tests/rewind_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core $(SDL_CFLAGS) -DHAVE_STB_VORBIS -o $@ \
		tests/rewind_test.c $(CORE) $(SDL_LIBS) -lm -lpthread

$(BUILD)/library_test: $(LIB) src/library/*.h src/core/bms.h src/core/sjis.h \
		tests/library_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/library -o $@ tests/library_test.c \
		$(LIB) -lm

$(BUILD)/library_group_test: $(LIB) src/library/*.h src/core/bms.h src/core/sjis.h \
		tests/library_group_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/library -o $@ tests/library_group_test.c \
		$(LIB) -lm

$(BUILD)/score_test: src/library/score.c src/library/config.c \
		src/library/score.h src/library/config.h tests/score_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/library -o $@ tests/score_test.c \
		src/library/score.c src/library/config.c -lm

$(BUILD)/sound_test: $(SOUND) src/core/*.h tests/sound_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core $(SDL_CFLAGS) -DHAVE_STB_VORBIS -o $@ \
		tests/sound_test.c $(SOUND) $(SDL_LIBS) -lm -lpthread

$(BUILD)/pathutil_test: $(SOUND) src/core/*.h tests/pathutil_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core $(SDL_CFLAGS) -DHAVE_STB_VORBIS -o $@ \
		tests/pathutil_test.c $(SOUND) $(SDL_LIBS) -lm -lpthread

RENDER  := src/render/bga.c src/render/movie.c src/render/pl_mpeg_impl.c \
           src/render/fontjp.c src/render/stb_truetype_impl.c

# macOS では H.264 (.mp4) バックエンドとして AVFoundation を使う
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
AVF_OBJ  := src/platform/movie_avf.m
AVF_LIBS := -framework AVFoundation -framework CoreMedia \
            -framework CoreVideo -framework Foundation
else
AVF_OBJ  :=
AVF_LIBS :=
endif
UNKO_CHART := $(HOME)/workspace/projects/miyoo-bms/test-charts/str3/extracted/unkosong-2011/uncorworld-unkosong2011/_unkosong_another.bml

realtime: $(BUILD)/realtime_test
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/realtime_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme 30

$(BUILD)/realtime_test: $(CORE) $(RENDER) src/core/*.h src/render/*.h \
		src/library/config.h src/library/config.c \
		src/platform/fontpath.c tests/realtime_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/realtime_test.c $(CORE) $(RENDER) src/library/config.c \
		src/platform/fontpath.c $(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm -lpthread

movietest: $(BUILD)/movie_test
	TMPDIR=$(TEST_TMPDIR) \
		FUEKEY169_UPSCALE_CACHE=$(CURDIR)/cache/upscale \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
		./$(BUILD)/movie_test $(UNKO_CHART)

# 主テスト曲 Spaceship（bmson + mp4 BGA）。mp4 再生の実検証は macOS 側
SPACESHIP_CHART := $(CURDIR)/test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_another.bmson

movietest-spaceship: $(BUILD)/movie_test
	TMPDIR=$(TEST_TMPDIR) \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
		./$(BUILD)/movie_test "$(SPACESHIP_CHART)"

$(BUILD)/movie_test: $(CORE) $(RENDER) src/core/*.h src/render/*.h \
		src/library/config.h src/library/config.c \
		src/platform/fontpath.c tests/movie_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/movie_test.c $(CORE) $(RENDER) src/library/config.c \
		src/platform/fontpath.c $(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm -lpthread

bgatest: $(BUILD)/bga_image_upscale_test
	@if [ -f "$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme" ]; then \
		TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/bga_image_upscale_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme; \
	else echo "skip (external chart not present): bga_image_upscale_test"; fi

$(BUILD)/bga_image_upscale_test: $(CORE) $(RENDER) src/core/*.h \
		src/render/*.h src/library/config.h src/library/config.c \
		src/platform/fontpath.c tests/bga_image_upscale_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/bga_image_upscale_test.c $(CORE) $(RENDER) src/library/config.c \
		src/platform/fontpath.c $(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm -lpthread

proto: $(BUILD)/play_prototype
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/play_prototype \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme

$(BUILD)/play_prototype: tests/play_prototype.c src/core/bms.c src/core/sjis.c \
		src/core/pathutil.c src/library/config.c src/library/config.h \
		src/platform/fontpath.c src/core/*.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/platform -Isrc/library \
		$(SDL_CFLAGS) -o $@ \
		tests/play_prototype.c \
		src/core/bms.c src/core/sjis.c src/core/pathutil.c \
		src/library/config.c src/platform/fontpath.c \
		$(SDL_LIBS) -lm

margins: $(BUILD)/play_prototype
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/play_prototype \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme \
		- tests/output/bga_margin_a1.png 1
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/play_prototype \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme \
		- tests/output/bga_margin_a2.png 2
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/play_prototype \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme \
		- tests/output/bga_margin_a3.png 3
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/play_prototype \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme \
		- tests/output/bga_margin_a4.png 4

uiproto: $(BUILD)/library_prototype
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/library_prototype $(MIYOO_CHARTS)/extracted \
		tests/output

UILIB   := src/library/library.c src/library/config.c \
           src/library/favorites.c src/library/playlist.c \
           src/core/bms.c src/core/sjis.c src/render/bga.c \
           src/render/movie.c src/render/pl_mpeg_impl.c \
           src/render/fontjp.c src/render/stb_truetype_impl.c \
           src/platform/fontpath.c

$(BUILD)/library_prototype: tests/library_prototype.c $(UILIB) \
		src/core/*.h src/library/*.h src/render/*.h src/platform/fontpath.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/library -Isrc/render -Isrc/platform \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/library_prototype.c $(UILIB) $(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm

GAMELIB := $(CORE) $(RENDER) src/library/config.c \
           src/library/i18n.c \
           src/platform/fontpath.c src/platform/game.c \
           src/platform/keycfg.c src/render/playview.c src/render/fx.c

gametest: $(BUILD)/game_test
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/game_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme 400

$(BUILD)/game_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/config.h tests/game_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/game_test.c $(GAMELIB) $(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm -lpthread

tailtest: $(BUILD)/tail_test
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/tail_test tests/fixtures/tail7k/tail7k.bms

$(BUILD)/tail_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/config.h tests/tail_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/tail_test.c $(GAMELIB) $(AVF_OBJ) \
		$(SDL_LIBS) $(AVF_LIBS) -lm -lpthread

$(BUILD)/layout_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/*.h tests/layout_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/layout_test.c $(GAMELIB) \
		$(SDL_LIBS) -lm -lpthread
# HS 2方式（倍率=旧式 / 表示時間=新基準）のスクロール速度実測
hstest: $(BUILD)/hs_test
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/hs_test /tmp/f169hstest

$(BUILD)/hs_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/*.h tests/hs_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/hs_test.c $(GAMELIB) \
		$(SDL_LIBS) -lm -lpthread

# キー数別レイアウトのスクリーンショット＋判定検証（5/7/9/10/14）
BMZ_9K := $(HOME)/workspace/projects/bmz-player-ref/data/songs/sample-playable-9k/sample-playable-9k.pms

layouts: $(BUILD)/layout_test
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/layout_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_5.bms \
		tests/output/play_layout_5k.png
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/layout_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme \
		tests/output/play_layout_7k.png
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/layout_test $(BMZ_9K) \
		tests/output/play_layout_9k.png
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/layout_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_10.bms \
		tests/output/play_layout_10k.png
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/layout_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_14.bme \
		tests/output/play_layout_14k.png

$(BUILD)/overlap_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/*.h tests/overlap_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/overlap_test.c $(GAMELIB) \
		$(SDL_LIBS) -lm -lpthread

# 数値表示の重なり検証（最悪ケース Judge）: 全モード（ゲージは縦のみ）
overlap-shots: $(BUILD)/overlap_test
	mkdir -p /tmp/overlap_shots
	@for mode in 5 7 9 10 14; do \
	  case $$mode in \
	    5)  chart=$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_5.bms ;; \
	    7)  chart=$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme ;; \
	    9)  chart=$(BMZ_9K) ;; \
	    10) chart=$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_10.bms ;; \
	    14) chart=$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_14.bme ;; \
	  esac; \
	  TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
	    ./$(BUILD)/overlap_test "$$chart" \
	    /tmp/overlap_shots/overlap_$${mode}k.png \
	    | grep -E "worst-case|widths" ; \
	done

$(BUILD)/resolution_test: $(GAMELIB) src/core/*.h src/render/*.h \
		src/platform/*.h src/library/*.h tests/resolution_test.c
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Isrc/core -Isrc/render -Isrc/platform -Isrc/library \
		-Isrc/core/third_party \
		$(SDL_CFLAGS) -DHAVE_STB_VORBIS -DHAVE_STB_TRUETYPE -DHAVE_STB_IMAGE -o $@ \
		tests/resolution_test.c $(GAMELIB) \
		$(SDL_LIBS) -lm -lpthread

restest: $(BUILD)/resolution_test
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/resolution_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme \
		/tmp/resolution_probe.png 1280 720 -1 71625

# レイアウト v2 のスクリーンショット（同一譜面・同一時刻。
# 横ゲージは 2026-12-06 に撤廃したため縦のみ。BGA が VM でも
# 描ける BMP 土台の aurora_7 を使う。時刻は自動 = 密度最大窓）
layouts-v2: $(BUILD)/layout_test
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		./$(BUILD)/layout_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme \
		tests/output/play_layout_v2_vertical.png - 1

check: test
	./$(BUILD)/core_test tests/fixtures/min7k.bms
	./$(BUILD)/core_test tests/fixtures/min5k.bms
	./$(BUILD)/core_test tests/fixtures/minpms.pms
	./$(BUILD)/core_test tests/fixtures/minpms_bme.pms
	./$(BUILD)/core_test tests/fixtures/minpms_bms.bms
	./$(BUILD)/core_test tests/fixtures/min_dp14.bms
	./$(BUILD)/core_test tests/fixtures/minbmson.bmson
	@if [ -f "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_beginner.bmson" ]; then ./$(BUILD)/core_test "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_beginner.bmson"; else echo "skip (not present): test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_beginner.bmson"; fi
	@if [ -f "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_normal.bmson" ]; then ./$(BUILD)/core_test "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_normal.bmson"; else echo "skip (not present): test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_normal.bmson"; fi
	@if [ -f "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_hyper.bmson" ]; then ./$(BUILD)/core_test "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_hyper.bmson"; else echo "skip (not present): test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_hyper.bmson"; fi
	@if [ -f "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_another.bmson" ]; then ./$(BUILD)/core_test "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_another.bmson"; else echo "skip (not present): test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_another.bmson"; fi
	@if [ -f "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_insane[syougun].bmson" ]; then ./$(BUILD)/core_test "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_insane[syougun].bmson"; else echo "skip (not present): test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_insane[syougun].bmson"; fi
	@if [ -f "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_insane[uzrpy - UZVERSE].bmson" ]; then ./$(BUILD)/core_test "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_insane[uzrpy - UZVERSE].bmson"; else echo "skip (not present): test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_insane[uzrpy - UZVERSE].bmson"; fi
	@if [ -f "$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_10.bms" ]; then ./$(BUILD)/core_test $(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_10.bms; else echo "skip (external chart not present): roop_aurora_10.bms"; fi
	@if [ -f "$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_14.bme" ]; then ./$(BUILD)/core_test $(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_14.bme; else echo "skip (external chart not present): roop_aurora_14.bme"; fi
	@if [ -f "$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme" ]; then \
		TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/bga_image_upscale_test \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme; \
	else echo "skip (external chart not present): bga_image_upscale_test"; fi
	@if [ -f "$(MIYOO_TESTS)/test.bms" ]; then \
		./$(BUILD)/rewind_test $(MIYOO_TESTS)/test.bms \
		tests/fixtures/min7k.bms; \
	else echo "skip (external test data not present): rewind_test"; fi
	./$(BUILD)/library_test tests/fixtures /tmp/f169libtest-fixtures
	./$(BUILD)/library_group_test tests/fixtures /tmp/f169grouptest
	./$(BUILD)/score_test /tmp/f169scoretest
	@if [ -f "$(MIYOO_TESTS)/test.bms" ] && \
		[ -f "$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme" ]; then \
		./$(BUILD)/sound_test $(MIYOO_TESTS) \
		$(MIYOO_CHARTS)/extracted/pack8/roop_aurora/roop_aurora_7.bme \
		$(MIYOO_TESTS)/test.bms; \
	else echo "skip (external test data not present): sound_test"; fi
	TMPDIR=$(TEST_TMPDIR) ./$(BUILD)/slice_test \
		tests/fixtures/bmson_slice/chart.bmson
	@if [ -f "test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_beginner.bmson" ]; then \
		TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/keyflow_test tests/fixtures/min7k.bms \
		"test-charts/[BOF22] Yossshy - Spaceship/spaceship_7keys_beginner.bmson"; \
	else echo "skip (external chart not present): keyflow_test"; fi
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/letterbox_test tests/fixtures/min7k.bms
	TMPDIR=$(TEST_TMPDIR) SDL_VIDEODRIVER=dummy \
		SDL_AUDIODRIVER=dummy \
		./$(BUILD)/genbga_test tests/fixtures/min7k.bms \
		/tmp/f169genbgatest
	TMPDIR=$(TEST_TMPDIR) SDL_AUDIODRIVER=dummy \
		./$(BUILD)/pathutil_test
	mkdir -p /tmp/f169i18ntest
	./$(BUILD)/i18n_test /tmp/f169i18ntest

clean:
	rm -rf $(BUILD)
