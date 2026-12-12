;;; guix.scm - paquet Guix de gAgent, construit depuis cette copie du dépôt
;;;
;;;   guix build -f guix.scm            construire (et lancer les tests)
;;;   guix shell -D -f guix.scm         environnement de développement
;;;   guix shell -f guix.scm            essayer agentplatform, agentview...
;;;   guix package -f guix.scm          installer dans son profil
;;;
;;; Seuls les fichiers suivis par git sont pris (build/ et dist/ exclus).

(use-modules (guix packages)
             (guix gexp)
             (guix git-download)
             (guix build-system cmake)
             ((guix licenses) #:prefix license:)
             (gnu packages bison)
             (gnu packages boost)
             (gnu packages cpp)
             (gnu packages flex)
             (gnu packages networking)
             (gnu packages pkg-config)
             (gnu packages python)
             (gnu packages textutils))

(define %source-dir (dirname (current-filename)))

(package
  (name "gagent")
  (version "2.0.1-git")
  (source (local-file %source-dir "gagent-checkout"
                      #:recursive? #t
                      #:select? (git-predicate %source-dir)))
  (build-system cmake-build-system)
  (arguments
   (list
    #:configure-flags
    #~(list "-DBUILD_EXAMPLES=OFF")
    #:imported-modules `(,@%cmake-build-system-modules
                         (guix build python-build-system))
    #:modules '((guix build cmake-build-system)
                ((guix build python-build-system) #:select (python-version))
                (guix build utils))
    #:phases
    #~(modify-phases %standard-phases
        (replace 'check
          (lambda* (#:key tests? parallel-tests? #:allow-other-keys)
            (when tests?
              ;; Les tests lancent de vrais processus, sockets et files ipc
              ;; dans /tmp : un seul à la fois, pour ne pas se gêner.
              (setenv "HOME" "/tmp")
              (invoke "ctest" "--output-on-failure" "-j" "1"))))
        (add-after 'install 'tidy-layout
          ;; Le projet installe à la racine du préfixe (disposition dist/) :
          ;; on range chaque fichier à sa place habituelle.
          (lambda* (#:key inputs #:allow-other-keys)
            (let* ((site (string-append #$output "/lib/python"
                                        (python-version
                                         (assoc-ref inputs "python"))
                                        "/site-packages"))
                   (share (string-append #$output "/share/gagent"))
                   (doc (string-append #$output "/share/doc/"
                                       #$name "-" #$version)))
              (mkdir-p site)
              (rename-file (string-append #$output "/python/gagent_py")
                           (string-append site "/gagent_py"))
              (delete-file-recursively (string-append #$output "/python"))
              (mkdir-p share)
              (rename-file (string-append #$output "/src")
                           (string-append share "/template"))
              (mkdir-p doc)
              (for-each (lambda (f)
                          (rename-file (string-append #$output "/" f)
                                       (string-append doc "/" f)))
                        '("LICENSE" "README.md"))))))))
  (native-inputs
   (list bison flex pkg-config))
  (inputs
   (list python))
  ;; Dépendances publiques : gAgentConfig.cmake cherche Boost, AgentCore.hpp
  ;; inclut libconfig.h++ et AclMQ.hpp zmq.h (libzmq lié en PUBLIC).
  (propagated-inputs
   (list boost libconfig nlohmann-json zeromq))
  (home-page "https://codeberg.org/hdd-robot/gAgent")
  (synopsis "C++17 library for FIPA multi-agent systems")
  (description
   "gAgent is a C++17 library for building multi-agent systems that follow
the FIPA standards: agents in their own processes, ACL messages over ZeroMQ,
AMS and DF platform services, interaction protocols, a shared environment
with subscriptions, virtual-time simulation, and Python and LLM agents.  It
comes with the @command{agentplatform} daemon and the @command{agentview}
web visualization.")
  (license license:gpl3+))
