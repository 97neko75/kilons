#include <new>
#include <vector>
#include <string>
#include <algorithm>
#include <array>
#include <type_traits>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>

static int constructed;
struct Object {
    int value;
    Object():value(42){constructed++;}
    ~Object(){if(--constructed==0)puts("C++ static destructors PASS");}
};
static Object global;
static Object &local() {static Object value;return value;}
struct alignas(64) Aligned {uint64_t value;};
int main() {
    if(constructed!=1 || global.value!=42 || local().value!=42 || constructed!=2)return 1;
    Object *p=new Object;
    if(p->value!=42 || constructed!=3)return 2;
    delete p;
    auto *a=new Aligned[3];
    if(((uintptr_t)a&63)!=0)return 3;
    a[2].value=17;
    delete[] a;
    void *q=::operator new(100,std::nothrow);
    if(!q)return 4;
    ::operator delete(q,std::nothrow);
    static_assert(std::is_same<int,int>::value && std::is_integral<unsigned>::value,"type traits");
    std::vector<int> numbers{4,1,3,2};
    numbers.push_back(5);
    std::sort(numbers.begin(),numbers.end());
    if(numbers.size()!=5 || numbers[0]!=1 || numbers[4]!=5)return 5;
    std::vector<Object> objects;
    objects.emplace_back();
    objects.emplace_back();
    if(objects.size()!=2 || objects[1].value!=42)return 6;
    std::string word="kilons";
    word+=word;
    word.push_back('!');
    std::string copy=word.substr(6,6);
    if(word.size()!=13 || copy!=std::string("kilons") || word.find("ons!")!=9)return 7;
    std::array<int,3> arr{{3,2,1}};
    std::sort(arr.begin(),arr.end());
    if(arr[0]!=1 || arr[2]!=3)return 8;
    puts("C++ containers and algorithms PASS");
    puts("C++ constructors, local guards, allocation and alignment PASS");
    return 0;
}
