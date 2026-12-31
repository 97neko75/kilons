#include "encoding.h"
int main(int argc,char **argv)
{
    return encoded_main(argc,argv,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/",6,"base64");
}
