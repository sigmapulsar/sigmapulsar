OMC ?= omc
SRC := $(sort $(wildcard src/[0-9]*.om))
UI_SRC := src/img/01_io.om src/img/02_deflate.om src/img/03_png.om src/img/04_qoi.om src/img/05_raw.om \
	src/ui/01_ui_core.om src/ui/03_ttf.om src/ui/02_font_raster.om src/ui/04_editor_picker.om \
	src/ui/08_canvas_gallery.om src/ui/09_sd_worker.om src/ui/10_studio_ui.om \
	src/ui/05_plat_web.om src/ui/06_plat_wayland.om

.PHONY: all clean

all: sigmapulsar sigmapulsar-ui

sigmapulsar: $(SRC)
	cat $(SRC) | $(OMC) > $@ && chmod +x $@

sigmapulsar-ui: $(UI_SRC)
	cat $(UI_SRC) | $(OMC) > $@ && chmod +x $@

clean:
	rm -f sigmapulsar sigmapulsar-ui
