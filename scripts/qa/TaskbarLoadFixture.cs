using System;
using System.Diagnostics;
using System.Collections.Generic;
using System.IO;
using System.Drawing;
using System.Threading;
using System.Security.Cryptography;
using System.Windows.Forms;
using System.Runtime.InteropServices;
class WinRustLoadFixture {
 [StructLayout(LayoutKind.Sequential)] struct RECT {public int L,T,R,B;}
 [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h,int a,out RECT r,int size);
 [STAThread] static void Main(string[] args) {
  if(args.Length!=1) return;
  var path=args[0];
  if(File.Exists(path)) return;
  if(SystemInformation.PowerStatus.PowerLineStatus != PowerLineStatus.Online) return;
  Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false);
  var ctx=new ApplicationContext(); var sw=Stopwatch.StartNew(); var forms=new List<Form>(); var ticks=new List<double>(); var events=new List<string>(); var workers=new List<Thread>();
  int stops=0, opens=0, closes=0, maxCount=0, step=0, hashes=0;
  Func<int,Form> make=delegate(int i) {
   var f=new Form();f.Text="WinRust Fixture "+i;f.StartPosition=FormStartPosition.Manual;f.Location=new Point(35+(i%4)*120,65+(i%6)*60);f.Size=new Size(480,285);f.BackColor=Color.FromArgb(34,46,62);
   var label=new Label();label.Text="Synthetic test window "+i+"\r\nNo user data";label.ForeColor=Color.White;label.Font=new Font("Segoe UI",16);label.AutoSize=true;label.Location=new Point(30,40);f.Controls.Add(label);
   f.Show();opens++;return f;
  };
  for(int i=1;i<=8;i++) forms.Add(make(i));
  int workersCount=Math.Max(1,Math.Min(4,Environment.ProcessorCount/4));
  for(int i=0;i<workersCount;i++){var th=new Thread(delegate() {
   var block=new byte[1024*1024]; using(var sha=SHA256.Create()){
    while(Volatile.Read(ref stops)==0 && sw.Elapsed.TotalSeconds<5) Thread.Sleep(30);
    while(Volatile.Read(ref stops)==0 && sw.Elapsed.TotalSeconds<35){
     var slice=Stopwatch.StartNew();while(slice.ElapsedMilliseconds<16){sha.ComputeHash(block);Interlocked.Increment(ref hashes);}Thread.Sleep(4);
    }
   }
  });th.IsBackground=true;workers.Add(th);th.Start();}
  var timer=new System.Windows.Forms.Timer();timer.Interval=50;double prev=sw.Elapsed.TotalMilliseconds;
  timer.Tick += delegate {
   double now=sw.Elapsed.TotalMilliseconds;ticks.Add(now-prev);prev=now;
   if(SystemInformation.PowerStatus.PowerLineStatus!=PowerLineStatus.Online || now>=45000){
    timer.Stop();Volatile.Write(ref stops,1);foreach(var f in forms) {if(!f.IsDisposed){f.Close();closes++;}}foreach(var th in workers)th.Join(1000);
    ticks.Sort();double p95=ticks.Count>0?ticks[(int)Math.Floor((ticks.Count-1)*.95)]:0; double maximum=ticks.Count>0?ticks[ticks.Count-1]:0;
    var rows=new List<string>();rows.Add("power="+SystemInformation.PowerStatus.PowerLineStatus);rows.Add("workers="+workersCount);rows.Add("elapsed_ms="+now.ToString("F1",System.Globalization.CultureInfo.InvariantCulture));rows.Add("ticks="+ticks.Count);rows.Add("p95_ms="+p95.ToString("F1",System.Globalization.CultureInfo.InvariantCulture));rows.Add("max_ms="+maximum.ToString("F1",System.Globalization.CultureInfo.InvariantCulture));rows.Add("opened="+opens);rows.Add("closed="+closes);rows.Add("maximized="+maxCount);rows.Add("sha256_blocks="+hashes);rows.AddRange(events);File.WriteAllLines(path,rows);ctx.ExitThread();return;
   }
   if(now>=2000+step*2000 && step<20){
    int i=step%8;var f=forms[i];
    if(step%4==0){f.WindowState=FormWindowState.Maximized;maxCount++;}
    else if(step%4==1){foreach(var x in forms){if(!x.IsDisposed)x.WindowState=FormWindowState.Normal;}}
    else if(step%4==2){f.WindowState=FormWindowState.Minimized;}
    else{f.Close();closes++;forms[i]=make(20+step);}
    var wa=Screen.PrimaryScreen.WorkingArea;events.Add("step="+step+" ms="+(int)now+" work="+wa.Left+","+wa.Top+","+wa.Right+","+wa.Bottom);step++;
   }
   foreach(var f in forms){if(!f.IsDisposed&&f.WindowState==FormWindowState.Maximized){RECT r;if(DwmGetWindowAttribute(f.Handle,9,out r,Marshal.SizeOf(typeof(RECT)))==0 && r.B>0){if(step==1||step==5||step==9||step==13||step==17){events.Add("maxframe="+r.L+","+r.T+","+r.R+","+r.B+" at_ms="+(int)now);}}}}
  };
  timer.Start();Application.Run(ctx);
 }
}