# ICU: Unicode (line breaking, normalisation, collation) for WebKit and
# HarfBuzz. Its build runs its own tools: a native build in host/ makes
# them, the cross build uses it. The data is one file, icudt76l.dat, in
# /system/data/icu/VERSION (shared by all programs; KST-198).
cd source
k_config_sub
cp config/mh-linux config/mh-unknown # ICU knows no WebAssembly platform: Linux settings (static only)
mkdir -p host
(cd host && CC=cc CXX=c++ CFLAGS=-O1 CXXFLAGS=-O1 AR=ar RANLIB=ranlib ../configure --disable-tests --disable-samples \
    --disable-extras --disable-icuio --disable-layoutex >/dev/null && make -j"$NPROC" >/dev/null)
mkdir -p cross
cd cross
CXXFLAGS="$CXXFLAGS -std=c++17" ../configure --host=$HOST --build="$(sh "$KROOT/build/debian/tools/config.guess")" --prefix=/usr --datadir=/system/data \
    --with-cross-build="$PWD/../host" --enable-static --disable-shared --with-data-packaging=archive \
    --disable-tests --disable-samples --disable-extras --disable-icuio --disable-layoutex --disable-tools \
    --disable-dyload
make -j"$NPROC"
k_install
v=$(sed -n 's/^#define U_ICU_VERSION "\(.*\)"/\1/p' ../common/unicode/uvernum.h)
mkdir -p "$OUT/data/icu/$v"
cp data/out/icudt*l.dat "$OUT/data/icu/$v/"
