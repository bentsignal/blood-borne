# For quick.sh and build.sh: the import libraries for the Blood linker, in guest/lib.
llvm-dlltool -m i386:x86-64 -d host/bbhost.def -l guest/lib/bbhost.lib
for l in SDL3 avformat avcodec avutil swscale swresample xxhash; do cp -u "/clang64/lib/lib$l.dll.a" "guest/lib/$l.lib"; done
