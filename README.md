# Mini Unix Shell

C dili ve POSIX standartlarına uygun olarak geliştirilmiş, eğitim amaçlı ancak endüstriyel kabuk (bash, zsh) özelliklerini (AST, Sınırsız Pipe, Arka Plan Süreçleri, Readline) barındıran bir Unix kabuk uygulamasıdır.

## Amaç

Bu proje, Marmara Üniversitesi Sistem Programlama dersi kapsamında tasarlanmıştır. Temel amacı, işletim sistemleri ve sistem programlama kavramlarının pratiğe dökülmesidir. Bu bağlamda, `fork`, `exec`, `wait` gibi sistem çağrılarının kullanılması, bir komut ayrıştırıcı (parser) inşa edilmesi, süreçler arası iletişim (IPC) ve senkronizasyon (synchronization) temellerinin kavranması hedeflenmiştir. Kullanıcı katmanından çekirdek katmanına kadar giden komut yolculuğu derinlemesine incelenmiştir.

## Tasarım

Kabuğumuzun yapısı **3 Katmanlı Mimari (3-Layer Architecture)** modeline dayanmaktadır:

1. **User Space (Kullanıcı Katmanı):** GNU Readline kütüphanesi ile yön tuşları, sekme (tab) tamamlaması ve komut geçmişine erişim sağlanarak girdi okunur. Girdi, bir Soyut Sözdizimi Ağacı'na (AST - Abstract Syntax Tree) dönüştürülür.
2. **Process Management (Süreç Yönetimi):** AST düğümleri üzerinde derinlik öncelikli (DFS) dolaşılarak süreç yaratma (fork) işlemleri ve mantıksal koşullar (`&&`, `||`) denetlenir.
3. **Kernel Space (Çekirdek Katmanı):** `execvp`, `waitpid`, `pipe`, `chdir` ve `dup2` gibi POSIX standart çağrıları aracılığıyla donanım ve işletim sistemi iletişimi sağlanır.

**Bypass Yönlendirme Mantığı:** `cd`, `exit` ve `history` gibi komutlar **dahili (built-in)** komutlardır. Bunlar harici bir programa devredilmez (fork/execvp çalışmaz), kabuk hafızasında *bypass* edilerek doğrudan işletilir.

## Kullanılan Sistem Programlama Kavramları

- **Süreç Yönetimi (Process Management):** `fork()` ile child process (alt süreç) kopyalanması ve `execvp()` ile komut belleğe yüklenmesi. Arka plan süreçleri (`&`) için ana kabuk bloklanmaz.
- **Süreçler Arası İletişim (IPC - Pipes):** `pipe()` fonksiyonu kullanılarak çoklu ve **sınırsız boru hattı** desteği sağlanmıştır. `dup2()` ile STDIN/STDOUT kanal yönlendirmeleri (Redirection `<, >, >>`) yapılmıştır.
- **Sinyal İşleme (Signal Handling) ve Zombi Avı:** Ana kabuk `SIGINT` (Ctrl+C) ve `SIGTSTP` (Ctrl+Z) sinyallerine karşı korunmuştur. Arka planda biten süreçlerin sistemde asılı kalarak Zombi Süreç (Zombie Process) olmasını engellemek adına `SIGCHLD` sinyali asenkron bir `sigaction` yakalayıcısı ile `waitpid(-1, NULL, WNOHANG)` kullanarak temizlenmiştir.
- **Senkronizasyon (Synchronization):** Arka plan süreçlerinin aynı anda `shell.log` dosyasına yazıp veriyi bozmasını engellemek için `pthread_mutex_t` kullanılarak Thread-Safe bir loglama mekanizması kurulmuştur.
- **Dairesel Tampon (Circular Buffer) Bellek Yönetimi:** Komut geçmişi (history), statik kaydırma (array shift) maliyeti olmadan $O(1)$ karmaşıklıkla dairesel tampon mimarisinde tutulur.

## Çalıştırma Adımları

Uygulamayı derlemek ve çalıştırmak için C11 standartlarını destekleyen bir `gcc` derleyicisi gereklidir. Projede POSIX `200809L` uzantısı kullanılmaktadır.

```bash
# Projeyi Derlemek için (Makefile kullanılır)
make

# Kabuğu Çalıştırmak için
./minishell

# Olası bir temizlik işlemi için
make clean
```

## Testler

Uygulamanın farklı katmanlarını doğrulamak için çeşitli testler uygulanmıştır:

1. **Basit Komut ve Argüman Testi:** 
   `ls -la` 
   Başarı durumu: Hedef dizin başarılı listelendi ve süre (ms) ölçüldü.
2. **Sınırsız Pipe ve AST Testi:** 
   `ps aux | grep root | wc -l`
   Başarı durumu: Üç ayrı süreç eşzamanlı çalışarak boru hattı üzerinden haberleşti, STDOUT doğrudan son komutun girdisine aktarıldı.
3. **Arka Plan Süreç (Background) Testi:** 
   `sleep 5 &`
   Başarı durumu: Shell bloke olmadı, yeni komut satırı açıldı. 5 saniye sonra `SIGCHLD` sinyaliyle zombi süreç başarıyla arka planda temizlendi.
4. **Mantıksal Operatörler Testi:**
   `mkdir test_klasoru && cd test_klasoru || echo "Hata olustu"`
   Başarı durumu: `mkdir` başarılı dönünce (exit code 0) `cd` işletildi, `||` operatörüne girmeden döngü tamamlandı.

## Karşılaşılan Problemler

1. **Deadlock ve Pipe Dosya Tanımlayıcı (FD) Sızıntısı:** 
   Zincirleme pipe (boru) komutlarında (`ls | grep`) alt süreçler okuma ucunda sonsuza kadar bekliyor ve terminal kilitleniyordu. Durum **Valf Metaforu** ile çözüldü: İşletim sisteminde bir borunun vanası (yazma ucu) ebeveyn süreçte açık unutulursa, okuyucu taraf EOF (Dosya Sonu) sinyalini asla alamaz. Hem `fork()` hem de ebeveyn tarafında kullanılmayan tüm gereksiz valfler titizlikle `close()` edilerek sızıntı ve kilitlenmeler önlendi.
2. **Zombi Süreç Oluşumu (Zombie Processes):** 
   Arka planda çalışan süreçler (`&`) sonlandığında ebeveyn kabuk tarafından `wait` edilmediği için sistem tablosunda yer kaplayan zombilere dönüşüyordu. `SA_RESTART` bayrağı ile donatılmış asenkron bir `SIGCHLD` sinyal dinleyicisi eklenerek ölen süreçlerin otonom olarak (kernel tarafından) toplanması sağlandı.
3. **Log Dosyasına Erişim Çakışması (Race Condition):** 
   Arka plan süreçleri ve ön plan süreci aynı anda `shell.log` dosyasına yazmaya çalıştığında satırlar birbirine giriyordu. <pthread.h> kütüphanesinden `pthread_mutex_t` eklenerek dosya yazma işlemleri senkronize edildi (Critical Section koruması).
4. **`strdup` Implicit Declaration Uyarıları:**
   Proje C11 standartlarında derlenirken, GCC katı uyarı seviyelerinde `strdup` gibi POSIX özel komutları tanıyamadı. Tüm dosyaların en üstüne `#define _POSIX_C_SOURCE 200809L` eklenerek POSIX 2008 API'lerinin tam desteği etkinleştirildi.
