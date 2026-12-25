// Informations de version des trois exécutables C# (onglet « Détails » des propriétés Windows).
// BuildInfo.Version vient de Version.cs, écrit par tools\package\package.ps1 (-Version).
using System.Reflection;
using System.Runtime.InteropServices;

#if UC1
[assembly: AssemblyTitle("One Piece Unlimited Cruise 1 - PC port")]
[assembly: AssemblyDescription("Starts One Piece Unlimited Cruise 1 (unofficial PC port)")]
#elif UC2
[assembly: AssemblyTitle("One Piece Unlimited Cruise 2 - PC port")]
[assembly: AssemblyDescription("Starts One Piece Unlimited Cruise 2 (unofficial PC port)")]
#else
[assembly: AssemblyTitle("OPUC Launcher")]
[assembly: AssemblyDescription("Installer and launcher for the unofficial One Piece Unlimited Cruise PC port")]
#endif
[assembly: AssemblyProduct("OPUC PC Port")]
[assembly: AssemblyCompany("Dorifto")]
[assembly: AssemblyCopyright("\u00A9 2026 Dorifto. Unofficial fan project, not affiliated with Bandai Namco or Nintendo")]
[assembly: AssemblyVersion(BuildInfo.Version)]
[assembly: AssemblyFileVersion(BuildInfo.Version)]
[assembly: AssemblyInformationalVersion(BuildInfo.Version)]
[assembly: ComVisible(false)]
