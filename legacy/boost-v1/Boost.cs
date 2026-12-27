using System;
using System.Diagnostics;
using System.IO;
using System.Text.RegularExpressions;

public sealed class Boost : IDisposable {
    readonly Process game;
    bool owned;
    public Boost(Process target) { game=target; }
    public string Set(bool active) {
        game.Refresh();
        var current=game.PriorityClass;
        if(owned && current!=ProcessPriorityClass.AboveNormal) owned=false;
        if(active && !owned && current==ProcessPriorityClass.Normal) {
            game.PriorityClass=ProcessPriorityClass.AboveNormal;
            owned=true;
        } else if(!active && owned) {
            game.PriorityClass=ProcessPriorityClass.Normal;
            owned=false;
        }
        game.Refresh();
        return game.PriorityClass.ToString();
    }
    public void Dispose() { if(owned && !game.HasExited) Set(false); }
    public static string Speed(string line) {
        var m=Regex.Match(line,@"Wall=[\d.]+ms/day \(([\d.]+) real days/s\)");
        return m.Success ? m.Groups[1].Value : null;
    }
    long offset;
    string rest="";
    public void ReadLog(string path,bool skip) {
        if(!File.Exists(path)) return;
        using(var f=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)){
            if(skip){offset=f.Length;return;}
            if(offset>f.Length){offset=0;rest="";}
            f.Position=offset;
            using(var r=new StreamReader(f)){
                string[] lines=(rest+r.ReadToEnd()).Split('\n');
                offset=f.Position;
                rest=lines[lines.Length-1];
                for(int i=0;i<lines.Length-1;i++){
                    string speed=Speed(lines[i]);
                    if(speed!=null) Console.WriteLine("{0:T}  HOI4-MT  {1} days/s",DateTime.Now,speed);
                    if(lines[i].Contains("SAFE MODE TRIGGERED") || lines[i].Contains("pass-through sleep")) Console.WriteLine(lines[i]);
                }
            }
        }
    }
}
