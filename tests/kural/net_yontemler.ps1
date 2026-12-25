# .NET'in kendi gözünden yöntemler: kural_check net çıktısıyla aynı biçimde.  net_yontemler.ps1 DOSYA ÇIKTI
param([string]$dosya, [string]$cikti)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Reflection; using System.Text;
public static class Yontemler {
  public static int Yaz(string f, string cikti) {
    AppDomain.CurrentDomain.ReflectionOnlyAssemblyResolve += (s, e) => Assembly.ReflectionOnlyLoad(AppDomain.CurrentDomain.ApplyPolicy(e.Name));
    var b = new StringBuilder(); int n = 0;
    const BindingFlags hepsi = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly;
    var a = Assembly.ReflectionOnlyLoadFrom(f);
    foreach (var t in a.GetTypes()) {
      var l = new System.Collections.Generic.List<MethodBase>(); l.AddRange(t.GetMethods(hepsi)); l.AddRange(t.GetConstructors(hepsi));
      foreach (var m in l) {
        int boy = 0, yakala = 0; uint sum = 0; MethodBody g = null;
        try { g = m.GetMethodBody(); } catch { continue; }
        if (g != null) { var il = g.GetILAsByteArray(); boy = il.Length; foreach (var x in il) sum = unchecked(sum * 31 + x); yakala = g.ExceptionHandlingClauses.Count > 0 ? 1 : 0; }
        b.Append(m.MetadataToken & 0xFFFFFF).Append('\t').Append(t.IsNested ? "" : t.Namespace ?? "").Append('\t').Append(t.Name).Append('\t').Append(m.Name).Append('\t').Append(boy).Append('\t').Append(yakala).Append('\t').Append(sum).Append('\n'); n++;
      }
    }
    File.WriteAllText(cikti, b.ToString(), new UTF8Encoding(false)); return n;
  }
}
'@
[Yontemler]::Yaz($dosya, $cikti)
