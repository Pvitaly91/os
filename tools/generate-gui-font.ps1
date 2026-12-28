param([string]$FontPath="$env:WINDIR\Fonts\DejaVuSansMono.ttf")
Add-Type -AssemblyName System.Drawing
$code=@"
using System;
using System.Drawing;
using System.Drawing.Text;
using System.Drawing.Imaging;
using System.IO;
using System.Text;
public static class GuiFontGenerator {
    static int U16(byte[] b,int i){return b[i]*256+b[i+1];}
    static int U32(byte[] b,int i){return (U16(b,i)<<16)|U16(b,i+2);}
    public static void Make(string path,string output,string license) {
        var fonts=new PrivateFontCollection();fonts.AddFontFile(path);
        using(var f=new Font(fonts.Families[0],14,FontStyle.Regular,GraphicsUnit.Pixel))
        using(var bmp=new Bitmap(9,14,PixelFormat.Format32bppArgb))
        using(var g=Graphics.FromImage(bmp)) {
            g.TextRenderingHint=TextRenderingHint.AntiAliasGridFit;
            var s=new StringBuilder("#pragma once\n#include <stdint.h>\n// DejaVu Sans Mono, 14px; 2-bit coverage, see GUI-FONT-LICENSE.txt.\nstatic const uint8_t gui_font[256][32]={\n");
            int[] extra={0x490,0x491,0x404,0x454,0x406,0x456,0x407,0x457,0x401,0x451};
            for(int c=0;c<256;c++){
                int u=c>=32&&c<=126?c:c>=128&&c<=175?0x410+c-128:c>=224&&c<=239?0x440+c-224:c>=240&&c<=249?extra[c-240]:32;
                g.Clear(Color.Black);
                g.DrawString(((char)u).ToString(),f,Brushes.White,new PointF(0,-2),StringFormat.GenericTypographic);
                byte[] glyph=new byte[32];
                for(int y=0;y<14;y++)for(int x=0;x<9;x++){int n=y*9+x;glyph[n/4]|=(byte)(((bmp.GetPixel(x,y).R*3+127)/255)<<((n%4)*2));}
                s.Append("    {");for(int i=0;i<32;i++){if(i>0)s.Append(',');s.Append("0x"+glyph[i].ToString("x2"));}s.Append("},\n");
            }
            s.Append("};\n");File.WriteAllText(output,s.ToString(),new UTF8Encoding(false));
        }
        byte[] b=File.ReadAllBytes(path);int off=0;
        for(int n=0;n<U16(b,4);n++){int p=12+16*n;if(Encoding.ASCII.GetString(b,p,4)=="name"){off=U32(b,p+8);break;}}
        var text=new StringBuilder("DejaVu Sans Mono (raster glyph derivative)\r\n\r\n");
        if(off!=0)for(int n=0;n<U16(b,off+2);n++){int p=off+6+n*12;int id=U16(b,p+6);if(U16(b,p)==3 && (id==0||id==13||id==14)){text.AppendLine(Encoding.BigEndianUnicode.GetString(b,off+U16(b,off+4)+U16(b,p+10),U16(b,p+8)));text.AppendLine();}}
        File.WriteAllText(license,text.ToString(),new UTF8Encoding(false));fonts.Dispose();
    }
}
"@
Add-Type -TypeDefinition $code -ReferencedAssemblies System.Drawing
$root=Split-Path $PSScriptRoot -Parent
[GuiFontGenerator]::Make($FontPath,(Join-Path $root 'src\graphics\gui_font.h'),(Join-Path $root 'src\graphics\GUI-FONT-LICENSE.txt'))
