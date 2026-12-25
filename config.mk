NAME:=cluterm
VERSION:=0.1.0
BUILD:=.build

DEFINE:=-DNAME='"$(NAME)"' -DVERSION='"$(VERSION)"'
FLAGS:=-Wall -Wextra -Wvla -pedantic -std=c11 -D_XOPEN_SOURCE=700
