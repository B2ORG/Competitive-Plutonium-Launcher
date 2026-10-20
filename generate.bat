@echo off
git submodule update --init --recursive --progress --depth 1
premake5 %* vs2022