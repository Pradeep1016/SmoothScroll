# macOS build (run on a Mac with Xcode Command Line Tools)
#   cd macos && make        -> builds ./SmoothScroll binary
#   cd macos && make app    -> builds ./SmoothScroll.app bundle

CC = clang
SRC = SmoothScroll.m
BIN = SmoothScroll
APP = SmoothScroll.app
FRAMEWORKS = -framework Cocoa -framework CoreGraphics -framework QuartzCore \
             -framework CoreVideo -framework ServiceManagement \
             -framework ApplicationServices
FLAGS = -x objective-c -fobjc-arc -O2 -Wall

all: $(BIN)

$(BIN): $(SRC)
	$(CC) $(FLAGS) $(SRC) -o $(BIN) $(FRAMEWORKS)

app: $(BIN)
	rm -rf $(APP)
	mkdir -p $(APP)/Contents/MacOS $(APP)/Contents/Resources
	cp $(BIN) $(APP)/Contents/MacOS/SmoothScroll
	cp Info.plist $(APP)/Contents/Info.plist
	codesign --force --deep --sign - $(APP) || true

clean:
	rm -rf $(BIN) $(APP)

.PHONY: all app clean
