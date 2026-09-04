#! /bin/sh
shopt -s nullglob
mkdir -p blobs

for file in ./asm/*.asm; do
    filename=$(basename "$file" .asm)
    nasm -f bin "$file" -o "./blobs/$filename.bin"
done
