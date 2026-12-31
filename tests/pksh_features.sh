# This script is also installed in the diagnostic guest image.
fail() { echo "pksh-features: FAIL $1"; exit 1; }
shopt -s expand_aliases || fail shopt
alias say='printf "%s\n" ' || fail alias
alias word='hello' || fail alias
value=$(say word) || fail substitution
[ "$value" = hello ] || fail alias-expansion
unalias say word || fail unalias
shopt -u expand_aliases || fail shopt

outer=outside
scope() {
    local outer=inside
    inner
    [ "$outer" = inside ] || fail local-restore
}
inner() {
    local outer=deep
    [ "$outer" = deep ] || fail local-nested
}
scope
[ "$outer" = outside ] || fail local-global

items=(one "two words" [5]=six)
items+=(seven)
[ "${#items[@]}" = 4 ] || fail array-count
[ "${items[1]}" = "two words" ] || fail array-value
[ "${items[6]}" = seven ] || fail array-append
(( total = 0 ))
for ((i=0; i<4; i++)); do
    ((total+=i))
done
[ "$total" = 6 ] || fail arithmetic
[ "$(( 0 && (1/0) ))" = 0 ] || fail short-circuit
[ "$(( 1 ? 9 : (1/0) ))" = 9 ] || fail ternary
[[ "alpha42" == alpha* && 5 -gt 2 ]] || fail conditional
[[ "alpha42" =~ ^alpha[0-9]+$ ]] || fail regex
[[ "alpha42" =~ ^([a-z]+)([0-9]+)$ ]] || fail capture
[ "${BASH_REMATCH[1]}:${BASH_REMATCH[2]}" = alpha:42 ] || fail capture-value
[[ ! -z "x" ]] || fail negation
shopt -s nullglob
set -- /tmp/pksh-nonexistent-*
[ "$#" = 0 ] || fail nullglob
shopt -u nullglob
old_directory=$(pwd)
cd /tmp || fail cd
[ "$(pwd -P)" = /tmp ] || fail pwd
cd - || fail cd-back
[ "$(pwd)" = "$old_directory" ] || fail cd-restore

result=
for item in a b; do
    case "$item" in
        a) result+=A ;&
        b) result+=B ;;&
        *) result+=C ;;
    esac
done
[ "$result" = ABCBC ] || fail case
mapfile -t lines <<'END'
one
two words
END
[ "${#lines[@]}" = 2 ] || fail mapfile-count
[ "${lines[1]}" = "two words" ] || fail mapfile-value
read -r first rest <<'END'
one two three
END
[ "$first:$rest" = "one:two three" ] || fail read
printf -v formatted '%s:%d' value 42 || fail printf
[ "$formatted" = value:42 ] || fail printf-value
printf -v quoted '%q' "two words" || fail quote
[ "$quoted" = 'two\ words' ] || fail quote-value
hash -r || fail hash-reset
hash -p /bin/echo pksh_example || fail hash-set
[ "$(hash -t pksh_example)" = /bin/echo ] || fail hash-lookup
hash -d pksh_example || fail hash-delete
[ "$(builtin printf '%s' builtin-ok)" = builtin-ok ] || fail builtin
[ "$(builtin command -v printf)" = printf ] || fail builtin-command
[ "$(kill -l SIGTERM)" = 15 ] || fail signal-name
[ "$(compgen -W 'start stop restart' st)" = "start
stop" ] || fail compgen-words
complete -o nospace -W 'start stop' service || fail complete
compopt -o nospace service || fail compopt
rule=$(complete -p service) || fail complete-print
complete -r service || fail complete-remove
eval "$rule" || fail complete-restore
complete -r service || fail complete-remove
completion_function() { COMPREPLY=(one two); }
[ "$(compgen -F completion_function t)" = "one
two" ] || fail compgen-function
enable -n echo || fail enable-disable
enable echo || fail enable-restore
echo "pksh-features: PASS"
