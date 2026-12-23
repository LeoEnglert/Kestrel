# GNU hello: the smallest autotools program, the pipeline's first check.
k_configure
make -j"$NPROC"
k_program hello
