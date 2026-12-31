# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the kernel's leaf classifier on components with no trailing NUL."""
from pathlib import Path
import subprocess
import sys
import tempfile

PATCH = Path(__file__).resolve().parents[3] / "patches/xnu/ios27/0058-rothko-ls-rename.patch"
PREFIX = """
#include <assert.h>
#include <stddef.h>
#include <string.h>
#define bcmp memcmp
struct componentname { const char *cn_nameptr; unsigned cn_namelen; };
"""
TEST = r"""
int main(void) {
    const char source[]="SystemDataOnly-com.apple.LaunchServices-a1B2c3D4-v9.csstore";
    char raw[59];
    assert(sizeof(source)-1==sizeof(raw));
    memcpy(raw,source,sizeof(raw));
    struct componentname cn={raw,59};
    assert(rothko_ls_destination(&cn)==2);
    for (unsigned i=0;i<59;++i) {
        raw[i]='!';
        assert(!rothko_ls_destination(&cn));
        raw[i]=source[i];
    }
    cn.cn_nameptr=raw+15;
    cn.cn_namelen=44;
    assert(rothko_ls_destination(&cn)==1);
    for (unsigned len=0;len<59;++len) {
        cn.cn_namelen=len;
        if (len!=44) assert(!rothko_ls_destination(&cn));
    }
    cn.cn_nameptr=NULL;
    cn.cn_namelen=44;
    assert(!rothko_ls_destination(&cn));
    return 0;
}
"""


def run(compiler):
    lines = PATCH.read_text().splitlines()
    start = lines.index("+static unsigned")
    stop = lines.index("+#endif", start)
    helper = "\n".join(line[1:] for line in lines[start:stop])
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder)/"component.c"
        output = Path(folder)/"component.exe"
        source.write_text(PREFIX+helper+TEST)
        subprocess.run([*compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-UNDEBUG",
                        source, "-o", output], check=True)
        subprocess.run([output], check=True)
    print("non-terminated user and system leaves and invalid components passed")


if __name__ == "__main__":
    run(sys.argv[1:] or ["clang"])
