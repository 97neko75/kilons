#include <algorithm>
#include <atomic>
#include <filesystem>
#include <iostream>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>
#include <cstdio>

struct Base { virtual ~Base() = default; };
struct Derived : Base { int value = 42; };
static int destroyed;
struct Guard { ~Guard() { ++destroyed; } };
static std::string &local() { static std::string value="guard"; return value; }

int main() {
    std::vector<int> v{4,2,3,1};
    std::sort(v.begin(),v.end());
    std::map<std::string,int> m{{"kilons",v[0]}};
    if(m["kilons"]!=1 || local()!="guard" || !std::filesystem::path("/tmp").is_absolute()) return 1;
    std::atomic<int> result{0};
    std::thread t([&]{result=std::accumulate(v.begin(),v.end(),0);});
    t.join();
    if(result!=10)return 2;
    Derived d; Base *b=&d;
    if(!dynamic_cast<Derived *>(b) || typeid(*b)!=typeid(Derived))return 3;
    try { Guard g; throw std::runtime_error("unwind"); }
    catch(const std::exception &e) { if(std::string(e.what())!="unwind" || destroyed!=1)return 4; }
    std::cout << "C++ libstdc++ containers, threads, RTTI and exceptions PASS\n";
    return 0;
}
