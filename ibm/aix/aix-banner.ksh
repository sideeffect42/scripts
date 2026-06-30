#!/usr/bin/ksh93

: "${COLUMNS:=80}" "${ROWS:=${LINES:-24}}"  # default term size

BANNER_TMPL='AIX'
BANNER=${BANNER_TMPL}
while ((${#BANNER} < COLUMNS))
do
	BANNER="${BANNER} ${BANNER}"
done
BANNER=${BANNER:0:$((COLUMNS))}

# split lines into ARGV
# TODO: replace tabs...
OLDIFS=$IFS; IFS=$'\n'; set -- '' $* ''; IFS=$OLDIFS; unset -v OLDIFS

nlines=$(($# > 1 ? $# : 1))
longest_line=23  # minimum width of message box
for _l
do
	longest_line=$((${#_l} > longest_line ? ${#_l} : longest_line))
done

msg_width=$((longest_line < (COLUMNS-8) ? (longest_line+(8-longest_line%8)) : COLUMNS))
margin=$(( ((COLUMNS-msg_width)/2)/2*2 ))

i=1
while ((i < ROWS))
do
	if ((i <= (ROWS/2 - nlines/2) || i > (ROWS/2 - nlines/2 + nlines)))
	then
		printf '%s\n' "${BANNER:0:$COLUMNS}"
	else
		printf "%s%$((msg_width/2 + ${#1}/2))s%$((msg_width/2 - ${#1}/2))s%s\\n" \
			"${BANNER:0:$margin}" "$1" '' "${BANNER:${#BANNER}-$margin}"
		shift
	fi
	((i+=1))
done
