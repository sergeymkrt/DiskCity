// Временная диагностика: из чего складывается разница между суммой размеров и занятым местом.
#include <windows.h>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>
struct S{unsigned long long n=0,len=0,alloc=0;};
int main(){
  std::vector<std::wstring> q{L"\\\\?\\C:\\"}; S all; std::unordered_map<long long,std::pair<unsigned,unsigned long long>> ids;
  std::unordered_map<std::wstring,S> top,topdup;
  alignas(8) static char buf[65536]; ULONGLONG t=GetTickCount64();
  while(!q.empty()){auto p=q.back();q.pop_back();
    HANDLE h=CreateFileW(p.c_str(),FILE_LIST_DIRECTORY,7,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(h==INVALID_HANDLE_VALUE)continue;
    std::wstring key=p.substr(4,p.find(L'\\',7)==std::wstring::npos?std::wstring::npos:p.find(L'\\',7)-4);
    if(p.find(L"\\WinSxS")!=std::wstring::npos)key=L"WinSxS";
    while(GetFileInformationByHandleEx(h,FileIdBothDirectoryInfo,buf,sizeof buf)){auto*i=(FILE_ID_BOTH_DIR_INFO*)buf;
      for(;;){std::wstring n(i->FileName,i->FileNameLength/2);
        if(n!=L"."&&n!=L".."){ if(i->FileAttributes&FILE_ATTRIBUTE_DIRECTORY){if(!((i->FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)&&IsReparseTagNameSurrogate(i->EaSize)))q.push_back(p+(p.back()==L'\\'?L"":L"\\")+n);}
          else{unsigned long long l=i->EndOfFile.QuadPart,a=i->AllocationSize.QuadPart;
            auto&x=ids[i->FileId.QuadPart];auto add=[&](S&s){++s.n;s.len+=l;s.alloc+=a;};
            add(all);add(top[key]);if(x.first++)add(topdup[key]);x.second=a;}}
        if(!i->NextEntryOffset)break;i=(FILE_ID_BOTH_DIR_INFO*)((char*)i+i->NextEntryOffset);}}
    CloseHandle(h);}
  unsigned long long uniq=0;for(auto&x:ids)uniq+=x.second.second;
  ULARGE_INTEGER tot,fr;GetDiskFreeSpaceExW(L"C:\\",nullptr,&tot,&fr);
  auto g=[](unsigned long long v){return v/1073741824.0;};
  printf("PROBE time %llu ms, files %llu, length %.1f GB, alloc %.1f, unique alloc %.1f, used %.1f, unique files %zu\n",GetTickCount64()-t,all.n,g(all.len),g(all.alloc),g(uniq),g(tot.QuadPart-fr.QuadPart),ids.size());
  std::vector<std::pair<std::wstring,S>> v(top.begin(),top.end());std::sort(v.begin(),v.end(),[](auto&a,auto&b){return a.second.len>b.second.len;});
  for(size_t i=0;i<v.size()&&i<10;++i){auto&d=topdup[v[i].first];printf("PROBE %ls: len %.1f alloc %.1f, repeated %.1f\n",v[i].first.c_str(),g(v[i].second.len),g(v[i].second.alloc),g(d.alloc));}
}
