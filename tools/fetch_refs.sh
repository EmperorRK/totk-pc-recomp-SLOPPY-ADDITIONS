#!/bin/sh
# Gets the projects this port learned from or uses code of, each at one commit, into refs/ (docs/building.md). Git ignores
# that folder; nothing in it is to be changed. What is there already at its commit stays as it is.
set -eu
cd "$(dirname "$0")/.."

# Whether the folder $1 has the commit $2, and with $3 also all commits before it. HEAD and origin/HEAD both have to be
# that commit: tools read the project's files as origin/HEAD:<path>. A folder that is no repository of its own would answer
# for this one, so its .git is looked for first.
is_there() {
    [ -e "$1/.git" ] || return 1
    [ "$(git -C "$1" rev-parse HEAD origin/HEAD 2>/dev/null | sort -u)" = "$2" ] || return 1
    [ -z "$3" ] || [ "$(git -C "$1" rev-parse --is-shallow-repository)" = false ]
}

# fetch <folder> <place on GitHub> <commit> [log]: "log" brings the commits before it as well. It is made beside the old
# folder, which goes only when the new one is complete. tools/build_xlate.py and tools/build_tkmerge.py read these lines.
unfinished=refs/.unfinished
fetch() {
    if is_there "refs/${1:?}" "$3" "${4:-}"; then
        echo "$1: up to date"
        return
    fi
    rm -rf "${unfinished:?}"
    git init -q "$unfinished"
    (
        cd "$unfinished"
        git remote add origin "https://github.com/$2.git"
        case ${4:-} in
            log) git fetch -q origin "$3" ;;
            *) git fetch -q --depth=1 origin "$3" ;;
        esac
        git update-ref refs/remotes/origin/HEAD "$3"
        git checkout -q --detach "$3"
    )
    rm -rf "refs/${1:?}"
    mv "$unfinished" "refs/$1"
    echo "$1: $3"
}

mkdir -p refs
fetch LASRecomp        peiikai/LASRecomp         a6b4f03844ecfb4012f18deff96da8b410aeafcd
fetch MacNativeGames   ly05010419/MacNativeGames d1509b4b62211265fad5449cf53cc9f13484ecc5 log   # tools/shader_list.py follows a file through it
fetch d2r-mobile       jhaizhou-ops/d2r-mobile   fae8c680fe98f79179cf3fab85f7a6c14ee28600
fetch nxnative         seedds/nxnative           99330eb81c873c3aafe9fc92194c9687d77fcdbb
fetch SwitchRecomp     bgyss/SwitchRecomp        0f99e1c5c1e78fdc8e01e58a0f8dc8622e82976b
fetch deko3d           devkitPro/deko3d          373bfd43d8b2d805fa2eb7d406dbb823032df958
fetch SavageWindRecomp Revivedx/SavageWindRecomp bf6146c14c37fee8781a601e5a544b93dff6d75e
fetch TkSharp          TKMM-Team/TkSharp         7e90148826d293cd79d92bdcc8decb7beb078cb7
