#!/bin/ksh
# alternatively: bash
set -e -u

# CONFIG_HMCS='*:hmca *:hmcb *:hmcc'
# CONFIG_HMCS='lpar-a-*:hmca lpar-b-*:hmcb'

usage() {
	echo "usage: $0 [-h] [-f] [-H HMC] -p LPAR"
	${1:+exit "$1"}
}

die() {
	printf '%s\n' "$*" >&2
	exit 1
}

ssh_hmc() { ssh -e none "$@"; }

hmc_is_alive() {
	case $(uname -s)
	in
		(*NT*)
			ping -n 1 "${1}" >/dev/null 2>&1 ;;
		(AIX|Linux|*BSD)
			ping -c 1 "${1}" >/dev/null 2>&1 ;;
	esac
}

hmc_determine_managed_system() {
	ssh_hmc -q -n "${1:?}" "lssyscfg -r sys -F name | while read -r _sys; do lssyscfg -r lpar -m \"\${_sys}\" -F name | grep -qxF -e $(printf %q "${LPAR}") && { echo \"\${_sys}\"; break; }; done"
}


FORCE_CLOSE=false
while getopts 'hfH:p:' _opt
do
	case ${_opt}
	in
		(h)
			usage 2 >&2
			;;
		(f)
			FORCE_CLOSE=true
			;;
		(H)
			hmc_is_alive "${OPTARG}" || die "error: HMC ${OPTARG} is not reachable..."
			HMC=${OPTARG}
			;;
		(p)
			LPAR=${OPTARG}
			;;
	esac
done
unset -v _opt

: "${LPAR:?no LPAR given$'\n'$(usage 1)}"

if test set = "${HMC:+set}"
then
	managed_system=$(hmc_determine_managed_system "${HMC}")
else
	# scan HMCs for LPAR
	for _x in ${CONFIG_HMCS-}
	do
		case ${LPAR-}
		in
			(${_x%:*})
				HMC=${_x##*:}
				managed_system=$(hmc_determine_managed_system "${HMC}") && break
				;;
		esac
	done
fi

test -n "${managed_system-}" || die "failed to determine HMC/managed system of LPAR ${LPAR}"

# set xterm title
printf 'Opening vterm to %s via HMC %s...\n' "${LPAR}" "${HMC}"
printf '\033]0;vterm: %s\077\n' "${LPAR}"

if ${FORCE_CLOSE?}
then
	echo 'Forcing existing vterm to be closed...'
	ssh_hmc -q -tt "${HMC}" "rmvterm -m $(printf %q "${managed_system}") -p $(printf %q "${LPAR}")" || :
fi

ssh_hmc -q -tt "${HMC}" "mkvterm -m $(printf %q "${managed_system}") -p $(printf %q "${LPAR}")" || rc=$?
echo
exit ${rc-0}
