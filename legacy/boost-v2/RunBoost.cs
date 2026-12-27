using System;
using System.Diagnostics;
using System.Threading;
using System.IO;
class Host {
    static volatile bool stop;
    static void Run(){
        const string dir=@"D:\SteamLibrary\steamapps\common\Hearts of Iron IV";
        string log=Path.Combine(dir,@"hoi4mt_logs\hoi4mt.log");
        Console.CancelKeyPress+=(s,e)=>{e.Cancel=true; stop=true;};
        Console.WriteLine("Waiting for HOI4...  Q = quit");
        while(!stop){
            if(Console.KeyAvailable && Console.ReadKey(true).Key==ConsoleKey.Q) return;
            foreach(var p in Process.GetProcessesByName("hoi4")) using(p){
                if(p.HasExited || !String.Equals(p.MainModule.FileName,Path.Combine(dir,"hoi4.exe"),StringComparison.OrdinalIgnoreCase)) continue;
                using(var b=new Boost(p)){
                    bool enabled=true;
                    Console.WriteLine("B = toggle priority | Q = restore and quit");
                    Console.WriteLine("Priority: "+b.Set(enabled));
                    if(File.GetLastWriteTimeUtc(log)>=p.StartTime.ToUniversalTime().AddSeconds(-1)) b.ReadLog(log,true); else b.ReadLog(log,true,false);
                    int count=0;
                    while(!stop && !p.WaitForExit(200)){
                        if(Console.KeyAvailable){
                            var k=Console.ReadKey(true).Key;
                            if(k==ConsoleKey.Q) return;
                            if(k==ConsoleKey.B) Console.WriteLine("Priority: "+b.Set(enabled=!enabled));
                        }
                        if(++count%5==0){
                            try { b.ReadLog(log,false); } catch(IOException) {}
                            if(count==60 && File.GetLastWriteTimeUtc(log)<p.StartTime.ToUniversalTime().AddSeconds(-1)) Console.WriteLine("No MT log yet. Check HOI4-MT activation.");
                        }
                    }
                }
                return;
            }
            Thread.Sleep(500);
        }
    }
    static void Main(){
        using(var m=new Mutex(false,"Local\\HOI4PriorityHost1")){
            if(!m.WaitOne(0)) return;
            try { Run(); } catch(Exception e){ Console.WriteLine(e.Message); Thread.Sleep(5000); }
        }
    }
}

