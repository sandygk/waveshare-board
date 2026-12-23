CXX ?= c++
MEDIA ?= ../../../media/videos
BUILD := build
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Wno-missing-field-initializers -Istubs -I../../components/brookesia_app_video

.PHONY: test clean poker-sim poker-tally-mock

test: $(BUILD)/test_video_source $(BUILD)/test_player_memory $(BUILD)/test_frame_pool $(BUILD)/test_close_on_home $(BUILD)/test_home_bar $(BUILD)/test_lcd_flush $(BUILD)/test_aerials $(BUILD)/test_orientation $(BUILD)/test_overlay $(BUILD)/test_dither $(BUILD)/test_settings $(BUILD)/test_battery $(BUILD)/test_timer $(BUILD)/test_timer_redraw $(BUILD)/test_chime $(BUILD)/test_pin $(BUILD)/test_wifi $(BUILD)/test_board_profile $(BUILD)/test_screen_idle $(BUILD)/test_sleep $(BUILD)/test_show_gate $(BUILD)/test_photos $(BUILD)/test_analog $(BUILD)/test_seconds_room $(BUILD)/test_favorites $(BUILD)/test_poker $(BUILD)/test_cameras $(BUILD)/test_camera_order $(BUILD)/test_flashlight $(BUILD)/test_orbit $(BUILD)/test_control_panel $(BUILD)/test_drop_four $(BUILD)/test_launcher $(BUILD)/upload_sim
	./$(BUILD)/test_player_memory
	./$(BUILD)/test_frame_pool
	./$(BUILD)/test_close_on_home
	./$(BUILD)/test_home_bar
	./$(BUILD)/test_lcd_flush
	./$(BUILD)/test_aerials
	./$(BUILD)/test_orientation
	./$(BUILD)/test_overlay
	./$(BUILD)/test_dither
	./$(BUILD)/test_settings
	./$(BUILD)/test_battery
	./$(BUILD)/test_timer
	./$(BUILD)/test_timer_redraw $(BUILD)
	./$(BUILD)/test_chime
	./$(BUILD)/test_pin
	./$(BUILD)/test_favorites $(BUILD)
	./$(BUILD)/test_wifi
	./$(BUILD)/test_board_profile $(BUILD) board_profile_gen.cmake ../../cmake ../../main/main.cpp
	./$(BUILD)/test_photos $(BUILD)
	./$(BUILD)/test_analog
	./$(BUILD)/test_seconds_room
	./$(BUILD)/test_poker $(BUILD)
	./$(BUILD)/test_screen_idle
	./$(BUILD)/test_sleep
	./$(BUILD)/test_show_gate
	./$(BUILD)/test_cameras
	./$(BUILD)/test_camera_order
	./$(BUILD)/test_flashlight
	./$(BUILD)/test_orbit
	./$(BUILD)/test_control_panel $(BUILD)
	./$(BUILD)/test_drop_four $(BUILD)
	./$(BUILD)/test_launcher $(BUILD)
	./$(BUILD)/test_video_source $(MEDIA) $(BUILD)
	python3 -I test_sd_upload.py $(BUILD)/upload_sim $(MEDIA) $(BUILD)
	python3 -I test_capture_log.py
	python3 -I test_make_nvr_local.py
	python3 -I test_make_wifi_local.py
	python3 -I test_encode_1up.py
	python3 -I test_sync_brother_repo.py
	python3 -E -P ../../tools/photo_picker/tests/test_photo_picker.py

CP_DEPS := $(wildcard ../../components/control_panel/*.hpp ../../components/control_panel/*.cpp) ../../main/lcd_flush_frame.hpp ../../main/lcd_flush_copy.hpp ../../main/lcd_io.cpp ../../components/system_volume/volume_level.hpp ../../components/screen_idle/screen_idle_logic.hpp ../../components/screen_idle/screen_idle.cpp ../../components/brookesia_app_flashlight/flashlight_logic.hpp ../../components/brookesia_app_flashlight/esp_brookesia_app_flashlight.cpp ../../main/lcd_flush.cpp ../../main/main.cpp ../../components/brookesia_app_orbit/esp_brookesia_app_orbit.cpp ../../components/brookesia_app_orbit/orbit_audio.cpp ../../components/brookesia_app_poker/esp_brookesia_app_poker.cpp ../../components/brookesia_app_video/video_player.cpp ../../components/brookesia_app_cameras/esp_brookesia_app_cameras.cpp ../../components/brookesia_app_timer/timer_audio.cpp ../../components/brookesia_app_settings/esp_brookesia_app_settings.cpp ../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp ../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp

# test_control_panel times the painter and scales it to the board, whose CPU has no vector unit the compiler uses:
# without the host's vectorizer the host runs the same kind of code the board does.
SCALAR := -fno-tree-vectorize -fno-tree-slp-vectorize

# The panel's real art: LVGL's Montserrat 20 (the sliders), Brookesia's Maison Neue Book 20 and status bar battery
# images (the status row).
MONTSERRAT_20 := ../../managed_components/lvgl__lvgl/src/font/lv_font_montserrat_20.c
BROOKESIA_CORE := ../../../vendor/ESP32-S3-Touch-AMOLED-2.16/examples/esp-idf/03_esp-brookesia/components/brookesia_core
MAISON_20 := $(BROOKESIA_CORE)/systems/base/assets/fonts/maison_neue_book/esp_brookesia_font_maison_neue_book_20.c
BROOKESIA_IMAGES := $(BROOKESIA_CORE)/systems/phone/assets/images/large
BATTERY_IMAGE_NAMES := level1 level2 level3 level4 charge
BATTERY_IMAGE_OBJS := $(patsubst %,$(BUILD)/battery_image_%.o,$(BATTERY_IMAGE_NAMES))

$(BUILD)/montserrat_20.o: $(MONTSERRAT_20) font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -DLV_LVGL_H_INCLUDE_SIMPLE -Ifont_stub -c -o $@ $<

$(BUILD)/maison_20.o: $(MAISON_20) font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -DLV_LVGL_H_INCLUDE_SIMPLE -Ifont_stub -c -o $@ $<

$(BUILD)/battery_image_%.o: $(BROOKESIA_IMAGES)/esp_brookesia_image_large_status_bar_battery_%_36_36.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -DLV_LVGL_H_INCLUDE_SIMPLE -Ifont_stub -c -o $@ $<

$(BUILD)/test_control_panel: test_control_panel.cpp $(CP_DEPS) ../../components/battery/battery.hpp ../../components/battery/battery.cpp $(BUILD)/montserrat_20.o $(BUILD)/maison_20.o $(BATTERY_IMAGE_OBJS) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(SCALAR) -I../../main -I../../components/control_panel -I../../components/system_volume -I../../components/screen_idle -I../../components/brookesia_app_flashlight -I../../components/display_brightness -Ifont_stub -o $@ test_control_panel.cpp $(BUILD)/montserrat_20.o $(BUILD)/maison_20.o $(BATTERY_IMAGE_OBJS) -lz

$(BUILD)/test_video_source: test_video_source.cpp ../../components/brookesia_app_video/video_source.cpp ../../components/brookesia_app_video/video_source.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_video_source.cpp ../../components/brookesia_app_video/video_source.cpp

$(BUILD)/test_player_memory: test_player_memory.cpp ../../components/brookesia_app_video/player_memory.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_player_memory.cpp

$(BUILD)/test_frame_pool: test_frame_pool.cpp ../../components/brookesia_app_video/frame_pool.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_frame_pool.cpp

$(BUILD)/test_close_on_home: test_close_on_home.cpp ../../main/close_on_home_plan.hpp ../../main/close_on_home.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../main -o $@ test_close_on_home.cpp

$(BUILD)/test_home_bar: test_home_bar.cpp ../../main/home_bar_rule.hpp ../../main/home_bar.cpp ../../main/main.cpp $(wildcard ../../components/brookesia_app_*/esp_brookesia_app_*.cpp) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../main -o $@ test_home_bar.cpp

$(BUILD)/test_lcd_flush: test_lcd_flush.cpp ../../main/display_tuning.hpp ../../main/lcd_flush_split.hpp ../../main/lcd_flush_frame.hpp ../../main/lcd_flush_bounce.hpp ../../main/lcd_flush_copy.hpp ../../main/lcd_flush_redraw.hpp ../../main/lcd_io_recover.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../main -o $@ test_lcd_flush.cpp

$(BUILD)/test_aerials: test_aerials.cpp ../../components/brookesia_app_aerials/aerials_shuffle.hpp ../../components/brookesia_app_aerials/aerials_index.hpp ../../components/brookesia_app_aerials/aerials_input.hpp ../../components/brookesia_app_aerials/aerials_caption.hpp ../../components/brookesia_app_aerials/aerials_clock.hpp ../../components/brookesia_app_aerials/aerials_keys.hpp ../../components/brookesia_app_aerials/aerials_layout.hpp ../../components/brookesia_app_aerials/aerials_compare.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_aerials -o $@ test_aerials.cpp

$(BUILD)/test_orientation: test_orientation.cpp ../../components/orientation/orientation_filter.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/orientation -o $@ test_orientation.cpp

$(BUILD)/test_overlay: test_overlay.cpp ../../components/brookesia_app_video/overlay_blend.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_overlay.cpp

$(BUILD)/test_dither: test_dither.cpp ../../components/brookesia_app_video/dither565.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_dither.cpp

$(BUILD)/test_settings: test_settings.cpp ../../components/display_brightness/brightness_level.hpp ../../components/brookesia_app_settings/settings_text.hpp ../../components/brookesia_app_settings/password_layout.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/display_brightness -I../../components/brookesia_app_settings -o $@ test_settings.cpp

$(BUILD)/test_wifi: test_wifi.cpp ../../components/wifi_station/wifi_networks.hpp ../../components/wifi_station/wifi_station.hpp ../../components/brookesia_app_settings/wifi_text.hpp ../../components/brookesia_app_settings/settings_text.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/wifi_station -I../../components/brookesia_app_settings -o $@ test_wifi.cpp

# Board profiles: runs the build's own wifi.local, nvr.local and board.local readers with cmake -P on fake files.
$(BUILD)/test_board_profile: test_board_profile.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_board_profile.cpp

$(BUILD)/test_battery: test_battery.cpp ../../components/battery/battery_logic.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/battery -o $@ test_battery.cpp

$(BUILD)/test_timer: test_timer.cpp ../../components/brookesia_app_timer/timer_logic.hpp ../../components/brookesia_app_timer/timer_draw.hpp ../../components/brookesia_app_timer/timer_layout.hpp ../../components/brookesia_app_aerials/pin_icon.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_timer -I../../components/brookesia_app_aerials -Ifont_stub -o $@ test_timer.cpp

$(BUILD)/timer_font.o: ../../components/brookesia_app_timer/assets/timer_font_digits_144.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -Ifont_stub -c -o $@ ../../components/brookesia_app_timer/assets/timer_font_digits_144.c

$(BUILD)/test_timer_redraw: test_timer_redraw.cpp $(BUILD)/timer_font.o ../../components/brookesia_app_timer/timer_logic.hpp ../../components/brookesia_app_timer/timer_draw.hpp ../../components/brookesia_app_timer/timer_layout.hpp ../../components/brookesia_app_timer/timer_redraw.hpp ../../components/brookesia_app_aerials/pin_icon.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_timer -I../../components/brookesia_app_aerials -Ifont_stub -o $@ test_timer_redraw.cpp $(BUILD)/timer_font.o -lz

$(BUILD)/test_pin: test_pin.cpp ../../components/brookesia_app_aerials/video_pin.hpp ../../components/brookesia_app_aerials/pin_icon.hpp ../../components/brookesia_app_aerials/aerials_layout.hpp ../../components/brookesia_app_aerials/aerials_shuffle.hpp ../../components/brookesia_app_timer/timer_logic.hpp ../../components/brookesia_app_timer/timer_draw.hpp ../../components/brookesia_app_timer/timer_layout.hpp ../../components/brookesia_app_timer/timer_redraw.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_timer -I../../components/brookesia_app_aerials -Ifont_stub -o $@ test_pin.cpp

FAV_DEPS := ../../components/brookesia_app_aerials/video_favorites.hpp ../../components/brookesia_app_aerials/heart_icon.hpp ../../components/brookesia_app_aerials/fav_pill.hpp ../../components/brookesia_app_aerials/pin_icon.hpp ../../components/brookesia_app_aerials/video_pin.hpp ../../components/brookesia_app_aerials/aerials_shuffle.hpp ../../components/brookesia_app_aerials/aerials_keys.hpp ../../components/brookesia_app_aerials/aerials_layout.hpp ../../components/brookesia_app_timer/timer_layout.hpp ../../components/brookesia_app_timer/timer_logic.hpp

$(BUILD)/test_favorites: test_favorites.cpp $(BUILD)/aerials_font_bold_22.o $(FAV_DEPS) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_timer -I../../components/brookesia_app_aerials -Ifont_stub -DCOMPONENTS_DIR='"$(abspath ../../components)"' -o $@ test_favorites.cpp $(BUILD)/aerials_font_bold_22.o -lz

$(BUILD)/test_chime: test_chime.cpp ../../components/brookesia_app_timer/timer_chime.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_timer -o $@ test_chime.cpp

AERIALS_FONTS := aerials_font_clock_80 aerials_font_clock_160 aerials_font_20 aerials_font_26 aerials_font_32 aerials_font_analog_39
AERIALS_FONT_OBJS := $(AERIALS_FONTS:%=$(BUILD)/%.o)

$(BUILD)/aerials_font_%.o: ../../components/brookesia_app_aerials/assets/aerials_font_%.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -Ifont_stub -c -o $@ $<

$(BUILD)/test_photos: test_photos.cpp $(AERIALS_FONT_OBJS) ../../components/brookesia_app_photos/photos_order.hpp ../../components/brookesia_app_photos/photos_timing.hpp ../../components/brookesia_app_photos/photos_date.hpp ../../components/brookesia_app_photos/photos_layout.hpp ../../components/brookesia_app_photos/photos_cut.hpp ../../components/brookesia_app_photos/photos_still.hpp ../../components/brookesia_app_video/still_frame.hpp ../../components/brookesia_app_video/video_player.cpp ../../components/brookesia_app_aerials/aerials_text.hpp ../../components/brookesia_app_aerials/aerials_text_fonts.hpp ../../components/brookesia_app_aerials/aerials_analog.hpp ../../components/brookesia_app_video/frame_pool.hpp ../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp ../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_photos -I../../components/brookesia_app_aerials -Ifont_stub -o $@ test_photos.cpp $(AERIALS_FONT_OBJS) -lz

$(BUILD)/test_seconds_room: test_seconds_room.cpp ../../components/brookesia_app_video/video_overlay.cpp ../../components/brookesia_app_video/video_overlay.hpp ../../components/brookesia_app_video/overlay_blend.hpp ../../components/brookesia_app_aerials/aerials_analog.hpp ../../components/brookesia_app_aerials/aerials_analog_slots.hpp ../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp stubs/freertos/semphr.h stubs/esp_heap_caps.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_aerials -Ifont_stub -o $@ test_seconds_room.cpp ../../components/brookesia_app_video/video_overlay.cpp

$(BUILD)/test_analog: test_analog.cpp $(BUILD)/aerials_font_analog_39.o ../../components/brookesia_app_aerials/aerials_analog.hpp ../../components/brookesia_app_aerials/aerials_analog_slots.hpp ../../components/brookesia_app_aerials/aerials_seconds.hpp ../../components/brookesia_app_video/video_player.cpp ../../components/brookesia_app_aerials/aerials_text.hpp ../../components/brookesia_app_aerials/aerials_keys.hpp ../../components/brookesia_app_aerials/aerials_layout.hpp ../../components/brookesia_app_photos/photos_analog.hpp ../../components/brookesia_app_photos/photos_layout.hpp ../../components/brookesia_app_video/overlay_blend.hpp ../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp ../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_aerials -I../../components/brookesia_app_photos -Ifont_stub -o $@ test_analog.cpp $(BUILD)/aerials_font_analog_39.o

$(BUILD)/test_screen_idle: test_screen_idle.cpp ../../components/screen_idle/screen_idle_logic.hpp ../../components/screen_idle/screen_idle.cpp ../../components/display_brightness/brightness_level.hpp ../../components/brookesia_app_timer/timer_logic.hpp ../../components/system_volume/volume_level.hpp ../../components/battery/battery_logic.hpp ../../components/battery/battery.cpp ../../main/main.cpp ../../main/board_sleep.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/screen_idle -I../../components/display_brightness -I../../components/brookesia_app_timer -I../../components/system_volume -I../../components/battery -o $@ test_screen_idle.cpp

$(BUILD)/test_sleep: test_sleep.cpp ../../components/screen_idle/screen_idle_logic.hpp ../../components/screen_idle/sleep_logic.hpp ../../main/board_sleep.cpp ../../components/brookesia_app_timer/timer_logic.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/screen_idle -I../../components/brookesia_app_timer -o $@ test_sleep.cpp

$(BUILD)/test_show_gate: test_show_gate.cpp ../../components/brookesia_app_video/show_gate.hpp ../../components/screen_idle/screen_idle_logic.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/screen_idle -o $@ test_show_gate.cpp

# camera_config.h as the build makes it: the built in order (no board.local), and camera_override_board.txt's.
CAMERA_GEN_DEPS := camera_config_gen.cmake ../../cmake/board_local.cmake ../../cmake/board_profile.cmake

$(BUILD)/camera_default/camera_config.h: $(CAMERA_GEN_DEPS) | $(BUILD)
	cmake -DCMAKE_DIR=../../cmake -DOUT=$(abspath $(BUILD))/camera_default -DBOARD_LOCAL_FILE=$(abspath $(BUILD))/camera_default/no_board.local -P camera_config_gen.cmake > /dev/null

$(BUILD)/camera_override/camera_config.h: $(CAMERA_GEN_DEPS) camera_override_board.txt | $(BUILD)
	cmake -DCMAKE_DIR=../../cmake -DOUT=$(abspath $(BUILD))/camera_override -DBOARD_LOCAL_FILE=$(abspath camera_override_board.txt) -P camera_config_gen.cmake > /dev/null

$(BUILD)/test_cameras: test_cameras.cpp $(BUILD)/camera_default/camera_config.h ../../components/brookesia_app_cameras/cam_md5.hpp ../../components/brookesia_app_cameras/cam_digest.hpp ../../components/brookesia_app_cameras/cam_http.hpp ../../components/brookesia_app_cameras/cam_view.hpp ../../components/brookesia_app_cameras/cam_live.hpp ../../components/brookesia_app_cameras/cam_spinner.hpp ../../components/brookesia_app_cameras/cam_slider.hpp ../../main/home_bar_rule.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_cameras -I$(BUILD)/camera_default -I../../main -o $@ test_cameras.cpp

$(BUILD)/test_camera_order: test_camera_order.cpp $(BUILD)/camera_override/camera_config.h ../../components/brookesia_app_cameras/cam_view.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_cameras -I$(BUILD)/camera_override -o $@ test_camera_order.cpp

$(BUILD)/test_flashlight: test_flashlight.cpp ../../components/brookesia_app_flashlight/flashlight_logic.hpp ../../components/display_brightness/brightness_level.hpp ../../components/screen_idle/screen_idle_logic.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../components/brookesia_app_flashlight -I../../components/display_brightness -I../../components/screen_idle -o $@ test_flashlight.cpp

ORBIT := ../../components/brookesia_app_orbit

$(BUILD)/test_orbit: test_orbit.cpp orbit_death_reference.inc ../../components/brookesia_app_video/still_frame.hpp $(wildcard $(ORBIT)/orbit_*.hpp) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(ORBIT) -o $@ test_orbit.cpp

$(BUILD)/upload_sim: upload_sim.cpp ../../main/usb_upload.cpp ../../main/screen_strip.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ upload_sim.cpp ../../main/usb_upload.cpp -lz -lpthread

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -rf $(BUILD)

POKER := ../../components/brookesia_app_poker
POKER_FONTS := poker_font_bold_22 poker_font_bold_20 poker_font_bold_18 poker_font_black_20 poker_font_black_18 poker_font_black_28 poker_font_rank_34 poker_font_bold_24 poker_font_bold_26 poker_font_black_32

$(BUILD)/poker_%.o: $(POKER)/assets/poker_%.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -Ifont_stub -c -o $@ $<

$(BUILD)/test_poker: test_poker.cpp poker_render.hpp poker_reference.inc $(wildcard $(POKER)/poker_*.hpp) $(POKER)/poker_ai_preflop.inc ../../components/brookesia_app_aerials/aerials_keys.hpp $(POKER_FONTS:%=$(BUILD)/%.o) $(BUILD)/poker_crown_60.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(POKER) -I../../components/brookesia_app_aerials -Ifont_stub -o $@ test_poker.cpp $(POKER_FONTS:%=$(BUILD)/%.o) $(BUILD)/poker_crown_60.o -lz

# Host renders of the victory tally and the menu (not part of test): build/poker_tally_mock OUT_DIR [felt.rgb565] (see poker_tally_mock.cpp).
poker-tally-mock: $(BUILD)/poker_tally_mock

$(BUILD)/poker_tally_mock: poker_tally_mock.cpp poker_render.hpp poker_reference.inc $(wildcard $(POKER)/poker_*.hpp) $(POKER_FONTS:%=$(BUILD)/%.o) $(BUILD)/poker_crown_60.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(POKER) -Ifont_stub -o $@ poker_tally_mock.cpp $(POKER_FONTS:%=$(BUILD)/%.o) $(BUILD)/poker_crown_60.o -lz

# The opponent simulator (not part of test): build/poker_sim all, match, table or time (see poker_sim.cpp).
poker-sim: $(BUILD)/poker_sim

$(BUILD)/poker_sim: poker_sim.cpp $(POKER)/poker_rules.hpp $(POKER)/poker_ai.hpp $(POKER)/poker_ai_preflop.inc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(POKER) -o $@ poker_sim.cpp

DROP4 := ../../components/brookesia_app_drop_four
DROP4_FONTS := dropfour_font_bold_22 dropfour_font_bold_20 dropfour_font_regular_17 dropfour_font_title_46

$(BUILD)/dropfour_%.o: $(DROP4)/assets/dropfour_%.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -Ifont_stub -c -o $@ $<

$(BUILD)/test_drop_four: test_drop_four.cpp $(wildcard $(DROP4)/drop_*.hpp) ../../components/brookesia_app_aerials/aerials_keys.hpp $(DROP4_FONTS:%=$(BUILD)/%.o) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(DROP4) -I../../components/brookesia_app_aerials -Ifont_stub -o $@ test_drop_four.cpp $(DROP4_FONTS:%=$(BUILD)/%.o) -lz

# The launcher's folders: the logic, the layout and a render with the real icons and Brookesia's Maison Neue fonts.
MAISON_DIR := $(BROOKESIA_CORE)/systems/base/assets/fonts/maison_neue_book
LAUNCHER_ICONS := ../../components/brookesia_app_photos/assets/esp_brookesia_app_icon_launcher_photos_112_112.c \
	../../components/brookesia_app_aerials/assets/esp_brookesia_app_icon_launcher_aerials_112_112.c \
	../../components/brookesia_app_timer/assets/esp_brookesia_app_icon_launcher_timer_112_112.c \
	../../components/brookesia_app_poker/assets/poker_icon_plain_112.c \
	../../components/brookesia_app_orbit/assets/esp_brookesia_app_icon_launcher_orbit_112_112.c \
	../../components/brookesia_app_drop_four/assets/esp_brookesia_app_icon_launcher_drop_four_112_112.c \
	../../components/brookesia_app_cameras/assets/esp_brookesia_app_icon_launcher_cameras_112_112.c \
	../../components/brookesia_app_flashlight/assets/esp_brookesia_app_icon_launcher_flashlight_112_112.c \
	../../components/brookesia_app_settings/assets/esp_brookesia_app_icon_launcher_settings_112_112.c
LAUNCHER_ICON_OBJS := $(patsubst %.c,$(BUILD)/launcher_icon_%.o,$(notdir $(LAUNCHER_ICONS)))
vpath %.c $(sort $(dir $(LAUNCHER_ICONS)))

$(BUILD)/launcher_icon_%.o: %.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -DLV_LVGL_H_INCLUDE_SIMPLE -Ifont_stub -c -o $@ $<

$(BUILD)/maison_16.o: $(MAISON_DIR)/esp_brookesia_font_maison_neue_book_16.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -DLV_LVGL_H_INCLUDE_SIMPLE -Ifont_stub -c -o $@ $<

$(BUILD)/maison_24.o: $(MAISON_DIR)/esp_brookesia_font_maison_neue_book_24.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -DLV_LVGL_H_INCLUDE_SIMPLE -Ifont_stub -c -o $@ $<

# The status bar's Wi-Fi and battery icons as main.cpp has them (Brookesia's 36 px images).
$(BUILD)/wifi_image_%.o: $(BROOKESIA_IMAGES)/esp_brookesia_image_large_status_bar_wifi_%_36_36.c font_stub/lvgl.h | $(BUILD)
	$(CC) -std=c11 -O2 -DLV_LVGL_H_INCLUDE_SIMPLE -Ifont_stub -c -o $@ $<

LAUNCHER_STATUS_OBJS := $(BUILD)/wifi_image_level3.o $(BUILD)/battery_image_level4.o

$(BUILD)/test_launcher: test_launcher.cpp ../../main/close_on_home.cpp ../../main/launcher_nav.hpp ../../main/launcher_layout.hpp ../../main/launcher_gesture.hpp ../../main/status_bar_look.hpp ../../main/home_bar_rule.hpp ../../main/launcher_folders.cpp ../../main/main.cpp ../../components/brookesia_app_video/dither565.hpp ../../components/screen_idle/screen_idle_logic.hpp $(BUILD)/maison_16.o $(BUILD)/maison_20.o $(BUILD)/maison_24.o $(LAUNCHER_ICON_OBJS) $(LAUNCHER_STATUS_OBJS) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I../../main -I../../components/screen_idle -Ifont_stub -o $@ test_launcher.cpp $(BUILD)/maison_16.o $(BUILD)/maison_20.o $(BUILD)/maison_24.o $(LAUNCHER_ICON_OBJS) $(LAUNCHER_STATUS_OBJS) -lz
