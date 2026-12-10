#pragma once
#include <stddef.h>
#include <string.h>
namespace oued {
// Protocol objects are flat, with unique ASCII keys. Reject trailing objects and
// duplicate keys before ArduinoJson (which otherwise keeps the last duplicate).
inline bool flatJson(const char *s,size_t n) {
  if(!n||n>255||memchr(s,0,n))return false;
  char keys[16][33];unsigned count=0;bool opened=false,closed=false,quoted=false,escape=false,expectKey=true,isKey=false;
  size_t start=0;
  for(size_t i=0;i<n;i++){
    char c=s[i];
    if(quoted){
      if(escape){escape=false;continue;}
      if(c=='\\'){if(isKey)return false;escape=true;continue;}
      if(c=='"'){
        quoted=false;
        if(isKey){
          size_t length=i-start;if(!length||length>32||count>=16)return false;
          for(size_t j=start;j<i;j++)if((unsigned char)s[j]<32||(unsigned char)s[j]>126)return false;
          memcpy(keys[count],s+start,length);keys[count][length]=0;
          for(unsigned j=0;j<count;j++)if(!strcmp(keys[j],keys[count]))return false;
          ++count;expectKey=false;
        }
      }
      continue;
    }
    if(c==' '||c=='\t'||c=='\r'||c=='\n')continue;
    if(closed)return false;
    if(!opened){if(c!='{')return false;opened=true;continue;}
    if(c=='{'||c=='['||c==']')return false;
    if(c=='}'){closed=true;continue;}
    if(c=='"'){quoted=true;isKey=expectKey;start=i+1;continue;}
    if(c==',')expectKey=true;
  }
  return opened&&closed&&!quoted&&count>0;
}
}
