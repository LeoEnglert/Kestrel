# GNU bc and dc (arbitrary precision calculators); no readline yet.
# libmath.h is made by running bc itself at build time: a native build in
# host/ makes it, the cross build uses it.
k_config_sub
k_keep_generated
mkdir -p host
(cd host && CC=cc CFLAGS=-O1 AR=ar RANLIB=ranlib ../configure >/dev/null && make -C lib >/dev/null && make -C bc libmath.h >/dev/null)
k_configure
cp host/bc/libmath.h bc/libmath.h
touch bc/libmath.h
make -C lib -j"$NPROC"
make -C bc -j"$NPROC" -o libmath.h
make -C dc -j"$NPROC"
k_program bc/bc bc
k_program dc/dc dc
