#include <windows.h>
#include <winioctl.h>
#include <cstdio>
#include <string>
#include <vector>
static double g(unsigned long long v){return v/1073741824.0;}
static unsigned long long real(const std::wstring&p){DWORD hi=0,lo=GetCompressedFileSizeW(p.c_str(),&hi);if(lo==INVALID_FILE_SIZE&&GetLastError())return ~0ull;return((unsigned long long)hi<<32)|lo;}
int wmain(int argc,wchar_t**argv){
 for(int k=1;k<argc;++k){unsigned long long len=0,al=0,zn=0,zl=0,ln=0,ll=0,la=0,rs=0,rl=0,rz=0,rzl=0;int shown=0;
  alignas(8) static char buf[65536];std::vector<std::wstring>q{std::wstring(L"\\\\?\\")+argv[k]};unsigned long long seen=0;
  while(!q.empty()){auto p=q.back();q.pop_back();HANDLE h=CreateFileW(p.c_str(),FILE_LIST_DIRECTORY,7,0,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,0);if(h==INVALID_HANDLE_VALUE)continue;
   while(GetFileInformationByHandleEx(h,FileFullDirectoryInfo,buf,sizeof buf)){auto*i=(FILE_FULL_DIR_INFO*)buf;for(;;){std::wstring n(i->FileName,i->FileNameLength/2);
    if(n!=L"."&&n!=L".."){auto f=p+L"\\"+n;if(i->FileAttributes&16){if(!(i->FileAttributes&0x400))q.push_back(f);}
     else{unsigned long long l=i->EndOfFile.QuadPart,a=i->AllocationSize.QuadPart;len+=l;al+=a;bool z=l&&!a,less=a&&a<l;
      if(z){++zn;zl+=l;}if(less){++ln;ll+=l;la+=a;}
      if((z||less)&&(++seen%50)==0&&rs<3000){auto r=real(f);if(r!=~0ull){++rs;(void)rl;if(z){rz+=r;rzl+=l;}
        if(shown++<6)printf("PROBE  sample attr 0x%lx len %llu entry %llu real %llu %ls\n",i->FileAttributes,l,a,r,f.c_str()+4);}}}}
    if(!i->NextEntryOffset)break;i=(FILE_FULL_DIR_INFO*)((char*)i+i->NextEntryOffset);}}CloseHandle(h);}
  printf("PROBE %ls: len %.2f entry %.2f | entry=0: %llu files %.2f GB | 0<entry<len: %llu files %.2f -> %.2f GB | zero samples: len %.4f real %.4f GB\n",argv[k],g(len),g(al),zn,g(zl),ln,g(ll),g(la),g(rzl),g(rz));fflush(stdout);}
}
