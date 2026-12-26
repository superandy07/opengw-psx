# OpenGW for PlayStation.
cmake_minimum_required(VERSION 3.21)

project(
	opengw-psx
	LANGUAGES    C ASM
	VERSION      0.1.0
	DESCRIPTION  "OpenGW PlayStation proof of concept"
)

psn00bsdk_add_executable(
	opengw GPREL
	main.c gfx.c fixed.c grid.c particles.c input.c player.c enemies.c spawner.c
	sound.c sfx_data.s music.c title.c scores.c memcard.c
)
target_compile_options(opengw PRIVATE -O2 -Wall -Wextra)

psn00bsdk_add_cd_image(
	iso      # Target name
	opengw   # Output file name (= opengw.bin + opengw.cue)
	iso.xml  # Path to config file
	DEPENDS opengw system.cnf
)

# sfx_data.s pulls in sfx.bin with .incbin: look for it here, and rebuild
# when it changes. Regenerate it with tools/make_sfx.py.
set_source_files_properties(
	sfx_data.s PROPERTIES
	INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}
	OBJECT_DEPENDS      ${CMAKE_CURRENT_SOURCE_DIR}/sfx.bin
)
