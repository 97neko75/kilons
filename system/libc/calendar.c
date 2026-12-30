/* Gregorian civil dates in UTC. The current system has one time zone.
 * All calculations use signed 64-bit days and seconds, including pre-1970. */
#include <time.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "locale_internal.h"

static const char *const months[]={"January","February","March","April","May","June",
                                   "July","August","September","October","November","December"};
static const char *const weekdays[]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
static const int month_days[]={31,28,31,30,31,30,31,31,30,31,30,31};
static struct tm calendar;
static char timestamp[26];

static long floor_div(long x,long unit)
{
    return x/unit-(x%unit<0);
}

static int leap(long year)
{
    return !(year%4) && (year%100 || !(year%400));
}

static int month_length(long year,int month)
{
    return month_days[month]+(month==1 && leap(year));
}

static long before_year(long year)
{
    long last=year-1;
    return 365*last+floor_div(last,4)-floor_div(last,100)+floor_div(last,400);
}

static long january(long year)
{
    return before_year(year)-before_year(1970);
}

static int weekday(long days)
{
    return (int)(((days+4)%7+7)%7);
}

struct tm *gmtime_r(const time_t *restrict source,struct tm *restrict out)
{
    long days=floor_div(*source,86400);
    long seconds=*source%86400;
    if(seconds<0)seconds+=86400;
    long lo=(long)INT_MIN+1900,hi=(long)INT_MAX+1901;
    if(days<january(lo) || days>=january(hi)){errno=EOVERFLOW;return NULL;}
    /* The full range of tm_year needs at most 32 comparisons. */
    while(hi-lo>1) {
        long mid=lo+(hi-lo)/2;
        if(january(mid)>days)hi=mid;
        else lo=mid;
    }
    int yday=(int)(days-january(lo)),month=0,day=yday;
    while(day>=month_length(lo,month)) {
        day-=month_length(lo,month);month++;
    }
    *out=(struct tm){.tm_year=(int)(lo-1900),.tm_mon=month,.tm_mday=day+1,
                     .tm_wday=weekday(days),.tm_yday=yday,.tm_hour=(int)(seconds/3600),
                     .tm_min=(int)(seconds/60%60),.tm_sec=(int)(seconds%60)};
    return out;
}

struct tm *gmtime(const time_t *source) {return gmtime_r(source,&calendar);}
struct tm *localtime_r(const time_t *restrict s,struct tm *restrict out) {return gmtime_r(s,out);}
struct tm *localtime(const time_t *source) {return gmtime(source);}

time_t timegm(struct tm *value)
{
    long years=floor_div(value->tm_mon,12);
    long year=(long)value->tm_year+1900+years;
    int month=(int)(value->tm_mon-12*years);
    long days=january(year)+value->tm_mday-1;
    for(int i=0;i<month;i++)days+=month_length(year,i);
    time_t time=((days*24+value->tm_hour)*60+value->tm_min)*60+value->tm_sec;
    if(!gmtime_r(&time,value))return (time_t)-1;
    return time;
}

time_t mktime(struct tm *value) {return timegm(value);}

static long iso_year(const struct tm *date,int *week)
{
    long year=(long)date->tm_year+1900;
    long thursday=january(year)+date->tm_yday+3-((date->tm_wday+6)%7);
    if(thursday<january(year))year--;
    else if(thursday>=january(year+1))year++;
    *week=(int)((thursday-january(year))/7+1);
    return year;
}

size_t strftime(char *restrict buf,size_t size,const char *restrict format,const struct tm *restrict d)
{
    if(!size)return 0;
    size_t used=0;
    long year=(long)d->tm_year+1900;
    while(*format) {
        if(*format!='%') {
            if(used+1>=size)return 0;
            buf[used++]=*format++;continue;
        }
        format++;
        if(*format=='E' || *format=='O')format++;
        if(!*format)return 0;
        char token=*format++,storage[64];
        const char *text=storage,*nested=NULL;
        long number=0;
        int width=2,week=0;
        switch(token) {
        case '%':text="%";break;
        case 'n':text="\n";break;
        case 't':text="\t";break;
        case 'a':case 'A':
            if((unsigned)d->tm_wday>=7)return 0;
            text=weekdays[d->tm_wday];break;
        case 'b':case 'B':case 'h':
            if((unsigned)d->tm_mon>=12)return 0;
            text=months[d->tm_mon];break;
        case 'c':nested="%a %b %e %T %Y";break;
        case 'D':case 'x':nested="%m/%d/%y";break;
        case 'F':nested="%Y-%m-%d";break;
        case 'T':case 'X':nested="%H:%M:%S";break;
        case 'r':nested="%I:%M:%S %p";break;
        case 'R':nested="%H:%M";break;
        case 'p':text=d->tm_hour>=12?"PM":"AM";break;
        case 'z':text="+0000";break;
        case 'Z':text="UTC";break;
        case 'C':number=floor_div(year,100);break;
        case 'd':case 'e':number=d->tm_mday;break;
        case 'H':number=d->tm_hour;break;
        case 'I':number=((long)d->tm_hour+11)%12+1;break;
        case 'j':number=(long)d->tm_yday+1;width=3;break;
        case 'm':number=(long)d->tm_mon+1;break;
        case 'M':number=d->tm_min;break;
        case 'S':number=d->tm_sec;break;
        case 'u':number=d->tm_wday?d->tm_wday:7;width=1;break;
        case 'w':number=d->tm_wday;width=1;break;
        case 'U':number=((long)d->tm_yday+7-d->tm_wday)/7;break;
        case 'W':number=((long)d->tm_yday+7-((d->tm_wday+6L)%7))/7;break;
        case 'V':case 'g':case 'G': {
            long iso=iso_year(d,&week);
            if(token=='V')number=week;
            else if(token=='g')number=(iso%100+100)%100;
            else {number=iso;width=4;}
            break;
        }
        case 'Y':number=year;width=4;break;
        case 'y':number=(year%100+100)%100;break;
        case 's':{struct tm tmp=*d;number=timegm(&tmp);width=1;break;}
        default:return 0;
        }
        if(nested) {
            if(!strftime(storage,sizeof storage,nested,d))return 0;
        } else if(text==storage) {
            if(snprintf(storage,sizeof storage,token=='e'?"%*ld":"%0*ld",width,number)<0)return 0;
        }
        size_t count=(token=='a'||token=='b'||token=='h')?3:strlen(text);
        if(count>=size-used)return 0;
        memcpy(buf+used,text,count);
        used+=count;
    }
    buf[used]=0;
    return used;
}

char *asctime_r(const struct tm *restrict d,char *restrict result)
{
    if(strftime(result,26,"%a %b %e %T %Y\n",d)!=25){errno=EOVERFLOW;return NULL;}
    return result;
}

char *asctime(const struct tm *d) {return asctime_r(d,timestamp);}
char *ctime_r(const time_t *restrict t,char *restrict out)
{
    struct tm date;
    return localtime_r(t,&date)?asctime_r(&date,out):NULL;
}
char *ctime(const time_t *t) {return ctime_r(t,timestamp);}

double difftime(time_t end,time_t beginning)
{
    return (double)((long double)end-(long double)beginning);
}

size_t strftime_l(char *restrict buf,size_t size,const char *restrict format,
                  const struct tm *restrict date,locale_t locale)
{
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return 0;}
    return strftime(buf,size,format,date);
}
