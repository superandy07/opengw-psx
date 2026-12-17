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
)
target_compile_options(opengw PRIVATE -O2 -Wall -Wextra)

psn00bsdk_add_cd_image(
	iso      # Target name
	opengw   # Output file name (= opengw.bin + opengw.cue)
	iso.xml  # Path to config file
	DEPENDS opengw system.cnf
)
