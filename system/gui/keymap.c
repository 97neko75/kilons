#include "app.h"
int kg_key_char(struct kg_keys *k,int code,int pressed) {
    static const char normal[128]={
        [2]='1',[3]='2',[4]='3',[5]='4',[6]='5',[7]='6',[8]='7',[9]='8',
        [10]='9',[11]='0',[12]='-',[13]='=',[14]='\b',[15]='\t',
        [16]='q',[17]='w',[18]='e',[19]='r',[20]='t',[21]='y',[22]='u',[23]='i',
        [24]='o',[25]='p',[26]='[',[27]=']',[28]='\n',[30]='a',[31]='s',
        [32]='d',[33]='f',[34]='g',[35]='h',[36]='j',[37]='k',[38]='l',
        [39]=';',[40]='\'',[41]='\x60',[43]='\\',[44]='z',[45]='x',[46]='c',
        [47]='v',[48]='b',[49]='n',[50]='m',[51]=',',[52]='.',[53]='/',
        [57]=' ',[96]='\n',[98]='/'
    };
    if(!k || code<0 || code>=128)return 0;
    int was=k->down[code];k->down[code]=!!pressed;
    if(code==58 && pressed && !was)k->caps=!k->caps;
    if(!pressed)return 0;
    int c=normal[code];
    int shift=k->down[42] || k->down[54];
    if(c>='a' && c<='z') {
        if(k->down[29] || k->down[97])return c-'a'+1;
        return (shift!=k->caps)?c-'a'+'A':c;
    }
    if(shift) {
        switch(c) {
        case '1':return '!';case '2':return '@';case '3':return '#';case '4':return '$';
        case '5':return '%';case '6':return '^';case '7':return '&';case '8':return '*';
        case '9':return '(';case '0':return ')';case '-':return '_';case '=':return '+';
        case '[':return '{';case ']':return '}';case ';':return ':';case '\'':return '"';
        case '\x60':return '~';case '\\':return '|';case ',':return '<';case '.':return '>';
        case '/':return '?';default:break;
        }
    }
    return c;
}
