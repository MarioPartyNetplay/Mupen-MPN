#!/usr/bin/env bash
#
# ./BundleDependencies.sh "./Bin/Release/Mupen-MPN.exe" "./Bin/Release/"
#
set -e

exe="$1"
bin_dir="$2"
path="${MINGW_PREFIX:-/${MSYSTEM,,}}/bin"

function copyForOBJ() {
    local deps=`objdump.exe -p $1 | grep 'DLL Name:' | sed -e "s/\t*DLL Name: //g"`
    while read -r line
	do
        findAndCopyDLL $line
    done <<< "$deps"
}

function findAndCopyDLL() {
    local file="$path/$1"
    
	if [ -f "$file" ] && [ ! -f "$bin_dir/$1" ]
	then
		cp "$file" "$bin_dir"
        copyForOBJ $file
		return 0
	fi

    return 0
}


for file in "$bin_dir"/*.exe "$bin_dir/Core"/*.dll "$bin_dir/Plugin"/*/*.dll
do
	echo "=> Copying dependencies for $file"
	copyForOBJ "$file"
done

windeployqt6 --exclude-plugins qpdf,qwebp,qgif,qtga,qtuiotouchplugin,qglib,qtiff,qmng,qwbmp \
				--no-translations "$exe"

# needed by Qt at runtime (names vary across OpenSSL/MSYS2 versions)
shopt -s nullglob
for dll in "$path"/libcrypto-*.dll "$path"/libssl-*.dll "$path"/libsrtp2*.dll  "$path"/libjpeg*.dll
do
    cp "$dll" "$bin_dir/"
done
shopt -u nullglob

# remove *.a files
find "$bin_dir/" -name '*.a' -delete

exit 0
